"""One local SQLite file per run. A minute, its receipts and checkpoint commit together."""

from hashlib import sha256
import json
import re

from . import audit
from .engine import advance, apply_event, initial_state


def encode(obj):
    return json.dumps(obj, ensure_ascii=False, allow_nan=False, sort_keys=True, separators=(",", ":"))


def digest(state):
    return sha256(encode(state).encode()).hexdigest()


def initialize(db, layout, seed):
    db.execute("PRAGMA journal_mode=WAL")
    db.execute("PRAGMA foreign_keys=ON")
    with db:
        db.execute("BEGIN IMMEDIATE")
        db.execute("""CREATE TABLE batch(
            seq INTEGER PRIMARY KEY, minute INTEGER NOT NULL UNIQUE, commands TEXT NOT NULL,
            events TEXT NOT NULL, checkpoint TEXT NOT NULL, digest TEXT NOT NULL)""")
        db.execute("""CREATE TABLE receipt(
            id TEXT PRIMARY KEY, seq INTEGER NOT NULL REFERENCES batch(seq),
            command TEXT NOT NULL, result TEXT NOT NULL)""")
        state = initial_state(layout, seed)
        db.execute("INSERT INTO batch VALUES(0,-1,'[]','[]',?,?)", (encode(state), digest(state)))


def _restore(raw, expected):
    state = json.loads(raw)
    if not isinstance(state, dict) or state.get("rules") != 1 or digest(state) != expected:
        raise ValueError("检查点损坏或规则版本不兼容")
    return state


def _unique(commands):
    if not isinstance(commands, list):
        raise ValueError("commands 应为数组")
    unique = {}
    for cmd in commands:
        cid = cmd.get("id") if isinstance(cmd, dict) else None
        if not isinstance(cid, str) or not re.fullmatch(r"[a-zA-Z0-9_./-]{1,96}", cid):
            raise ValueError("每条命令需要有效 id")
        if cid in unique and encode(unique[cid]) != encode(cmd):
            raise ValueError(f"同一 id 对应不同命令 {cid}")
        unique[cid] = cmd
    return unique


def submit(db, at, commands):
    """Serialize writers. Re-delivery returns the original result, even after a restart."""
    if type(at) is not int or at < 0:
        raise ValueError("时间必须是非负整数分钟")
    unique = _unique(commands)
    with db:
        db.execute("BEGIN IMMEDIATE")
        receipts, fresh = {}, []
        for cid, cmd in unique.items():
            row = db.execute("SELECT command,result FROM receipt WHERE id=?", (cid,)).fetchone()
            if row is None:
                fresh.append(cmd)
            elif row[0] == encode(cmd):
                receipts[cid] = json.loads(row[1])
            else:
                raise ValueError(f"同一 id 对应不同命令 {cid}")
        if fresh or not commands:
            seq, last, raw, expected = db.execute(
                "SELECT seq,minute,checkpoint,digest FROM batch ORDER BY seq DESC LIMIT 1"
            ).fetchone()
            if at <= last:
                raise ValueError("新输入按分钟递增，同一分钟的命令请放入同一批")
            state = _restore(raw, expected)
            events = advance(state, at, fresh)
            db.execute("INSERT INTO batch VALUES(?,?,?,?,?,?)",
                       (seq + 1, at, encode(fresh), encode(events), encode(state), digest(state)))
            receipts.update((e["id"], e) for e in events if "id" in e)
            db.executemany("INSERT INTO receipt VALUES(?,?,?,?)",
                           [(c["id"], seq + 1, encode(c), encode(receipts[c["id"]])) for c in fresh])
        return [receipts[c["id"]] for c in commands]


def verify(db):
    """Replay facts and re-run commands independently, checking every persisted batch."""
    cursor = db.execute("SELECT * FROM batch ORDER BY seq")
    genesis = cursor.fetchone()
    if genesis is None or genesis[:4] != (0, -1, "[]", "[]"):
        raise ValueError("缺少初态")
    state = _restore(*genesis[4:])
    folded = initial_state(state["layout"], state["seed"])
    if folded != state:
        raise ValueError("初态不符合规则")
    history = []
    previous, seq, count = -1, 0, 0
    for n, at, inputs, recorded, raw, expected in cursor:
        if n != seq + 1 or at <= previous:
            raise ValueError("输入序号或时间不连续")
        commands, events = json.loads(inputs), json.loads(recorded)
        if len(_unique(commands)) != len(commands):
            raise ValueError("重复的已提交命令")
        if encode(advance(state, at, commands)) != recorded:
            raise ValueError(f"第 {n} 批命令无法复现事件")
        results = {}
        for event in events:
            apply_event(folded, event)
            if "id" in event:
                results[event["id"]] = encode(event)
        for cmd in commands:
            cid = cmd["id"]
            row = db.execute("SELECT seq,command,result FROM receipt WHERE id=?", (cid,)).fetchone()
            if row != (n, encode(cmd), results[cid]):
                raise ValueError(f"回执不一致 {cid}")
        _restore(raw, expected)
        if digest(folded) != expected or digest(state) != expected:
            raise ValueError(f"第 {n} 批回放状态不一致")
        history.extend(events)
        previous, seq, count = at, n, count + len(commands)
    if db.execute("SELECT COUNT(*) FROM receipt").fetchone()[0] != count:
        raise ValueError("回执数量不符")
    audit.check(state, history)
    return state, history


def resume(db, seq):
    """Recompute the remaining input stream from a single saved checkpoint."""
    row = db.execute("SELECT checkpoint,digest FROM batch WHERE seq=?", (seq,)).fetchone()
    if row is None:
        raise ValueError("检查点序号越界")
    state = _restore(*row)
    for at, inputs, expected in db.execute(
            "SELECT minute,commands,digest FROM batch WHERE seq>? ORDER BY seq", (seq,)):
        advance(state, at, json.loads(inputs))
        if digest(state) != expected:
            raise ValueError(f"第 {at} 分钟恢复失败")
    return state


def observations(events, actor):
    """Only first-hand events and notices belonging to this resident's requests."""
    requests = set()
    for event in events:
        if actor in (event.get("actor"), event.get("to")):
            if event["kind"] == "ask":
                requests.add(event["id"])
            yield event
        elif event.get("promise") in requests:
            yield event
