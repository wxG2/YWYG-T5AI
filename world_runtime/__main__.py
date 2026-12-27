"""YWYG 三人小镇 P0a · 离线运行和只读回放。"""

import argparse
from collections import Counter
from contextlib import closing
from datetime import datetime
import json
from pathlib import Path
import sqlite3

from . import journal, scenarios
from .layout import demo_layout, import_layout


OUTPUT = Path(__file__).resolve().parents[1] / "generated" / "world_runtime"


def read_json(path):
    with path.open("rb") as stream:
        raw = stream.read(1048577)
    if len(raw) > 1048576:
        raise ValueError("单个输入文件不能超过 1 MiB")
    return json.loads(raw.decode("utf-8"))


def scenario(args):
    if args.snapshot:
        layout = import_layout(read_json(args.snapshot), args.cards)
    else:
        layout = demo_layout(args.cards)
    if args.input:
        rows = read_json(args.input)
        if not isinstance(rows, list) or not rows:
            raise ValueError("输入应为非空的命令批次数组")
        batches = []
        for row in rows:
            if not isinstance(row, dict) or set(row) != {"at", "commands"}:
                raise ValueError("每批只含 at 和 commands")
            if type(row["at"]) is not int or not 0 <= row["at"] <= 365 * 1440:
                raise ValueError("离线输入的 at 应在 0 到 525600 世界分钟之间")
            batches.append((row["at"], row["commands"]))
    else:
        batches = scenarios.survey(layout) if args.snapshot else scenarios.demo(layout)
    return layout, batches


def summary(state, events, verbose, resident):
    layout, drops = state["layout"], state["drops"]
    names = layout["names"]
    labels = {a: f"{name}({a})" if list(names.values()).count(name) > 1 else name
              for a, name in names.items()}
    if resident is not None:
        if resident not in names:
            raise ValueError("存档中没有这个角色 ID")
        events = journal.observations(events, resident)
        print(f"{labels[resident]} 的亲历事件与约定通知")
    else:
        print("出生格  " + "  ".join(f"{a}={names[a]}@{c}" for a, c in layout["spawns"].items()))
        print(f"水源 {layout['source']} · 花盆 {layout['pot']} · 种子 {state['seed']}")
    for e in events:
        if verbose:
            print(journal.encode(e))
            continue
        who = labels.get(e.get("actor"), "未知角色")
        other = labels.get(e.get("to"), "")
        kind = e["kind"]
        if kind == "ask":
            task = "送水" if e["task"] == "give" else "浇花"
            action = f"{who} 请求 {other} {task}，期限为第 {e['deadline']} 分钟"
        elif kind in ("accept", "decline"):
            action = f"{who} {'接受' if kind == 'accept' else '拒绝'}请求 {e['promise']}"
        elif kind in ("collect", "water"):
            action = f"{who} {'取水' if kind == 'collect' else '浇花消耗'} {e['drop']}"
        elif kind == "give":
            action = f"{who} 把 {e['drop']} 交给 {other}"
        elif kind in ("expired", "fulfilled", "superseded"):
            result = {"expired": "已到期", "fulfilled": "已履约", "superseded": "由他人完成"}[kind]
            action = f"约定 {e['promise']} {result}" + (f" · 凭据 {e['evidence']}" if "evidence" in e else "")
        elif kind == "rejected":
            action = f"{who} 的 {e['id']} 被拒绝 · {e['reason']}"
        elif kind == "day":
            action = "今日长出 1 片新叶" if e["leaf"] else "今日没有长叶"
        else:
            continue
        print(f"{e['at']:>5} 分  {action}")
    if resident is not None:
        person = state["residents"][resident]
        print(f"第 {state['minute']} 分钟 · 位置 {person['cell']} · 体力 {person['energy']}"
              f" · 持水 {list(drops.values()).count(resident)}")
        return
    counts = Counter(drops.values())
    carried = sum(counts[a] for a in names)
    print(f"共 {state['minute']} 世界分钟 · 叶片 {state['leaves']} · 水滴 {len(drops)}"
          f" = 水源 {counts['@source']} + 随身 {carried} + 已用 {counts['@used']}")
    print("事件、输入回放与独立核账通过 · SHA-256", journal.digest(state))


def main():
    parser = argparse.ArgumentParser(prog="python3 -m world_runtime", description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    demo = commands.add_parser("demo", help="加速执行固定输入，每次新建一份存档")
    demo.add_argument("--db", type=Path, help="新 SQLite 文件，已有文件不会被覆盖")
    demo.add_argument("--seed", type=int, default=42)
    demo.add_argument("--cards", nargs=3, metavar=("A", "B", "C"), help="三个本地角色 ID")
    demo.add_argument("--snapshot", type=Path, help="完整 /world/state JSON，默认执行取水巡检")
    demo.add_argument("--input", type=Path, help="用 JSON 批次代替预设输入")
    replay = commands.add_parser("replay", help="只读核对历史")
    replay.add_argument("db", type=Path)
    replay.add_argument("--as", dest="resident", metavar="ID", help="只看某个角色亲历的事件和约定通知")
    for command in (demo, replay):
        command.add_argument("--events", action="store_true", help="逐项显示原始事件")
    args = parser.parse_args()
    try:
        if args.command == "demo":
            layout, batches = scenario(args)
            path = args.db or OUTPUT / datetime.now().strftime("town-%Y%m%d-%H%M%S-%f.sqlite3")
            if not args.db:
                OUTPUT.mkdir(mode=0o700, parents=True, exist_ok=True)
            path.touch(mode=0o600, exist_ok=False)
            print("离线固定输入 · 无模型调用 · 新存档", path)
            with closing(sqlite3.connect(path)) as db:
                journal.initialize(db, layout, args.seed)
                for at, entries in batches:
                    journal.submit(db, at, entries)
        else:
            path = args.db
            print("只读回放", path)
        with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)) as db:
            db.execute("BEGIN")
            state, events = journal.verify(db)
        summary(state, events, args.events, getattr(args, "resident", None))
    except (OSError, sqlite3.Error, ValueError, KeyError, TypeError, OverflowError, RecursionError) as error:
        parser.exit(1, f"小镇运行失败 · {error}\n")


if __name__ == "__main__":
    main()
