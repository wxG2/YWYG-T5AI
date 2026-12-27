"""Reproduce the P0a acceptance workload without models, devices or personal cards."""

from collections import Counter
from contextlib import closing
import random
import sqlite3

from .journal import digest, initialize, resume, submit, verify
from .layout import demo_layout
from .scenarios import demo


def _exercise(seed):
    layout = demo_layout()
    actors = list(layout["homes"])
    rng = random.Random(seed)
    yield from demo(layout)
    for day in range(1, 30):
        rng.shuffle(actors)
        for offset, kind, goals in [(1, "rest", ()), (70, "move_to", (80, 94, 95)),
                                    (240, "collect", ()), (300, "move_to", (84, 100, 99)),
                                    (480, "water", ()), (600, "rest", ())]:
            at = day * 1440 + offset
            commands = [dict(id=f"{at}/{a}", kind=kind, actor=a) for a in actors]
            if goals:
                for cmd, cell in zip(commands, rng.sample(goals, 3)):
                    cmd["cell"] = cell
            yield at, commands
    yield 30 * 1440, []


def _fuzz(seed):
    rng = random.Random(seed)
    actors = list(demo_layout()["homes"])
    for i in range(100):
        actor, target = rng.sample(actors, 2)
        choice = rng.choice([
            dict(kind="move_to", cell=rng.randrange(-20, 170)), dict(kind="move_to", cell=True),
            dict(kind="rest"), dict(kind="wait"), dict(kind="give", to=target),
            dict(kind="collect"), dict(kind="water"), dict(kind="set_inventory", drops=-1),
            dict(kind="ask", task="give", to=target), dict(kind="accept", promise=str(i - 1)),
            dict(kind="ask", task="water", to=["invalid"]), dict(kind="water", drop="d99"),
        ])
        yield i * 45, [dict(id=str(i), actor=actor, **choice)]


def _run(seed, batches):
    with closing(sqlite3.connect(":memory:")) as db:
        initialize(db, demo_layout(), seed)
        for at, commands in batches:
            submit(db, at, commands)
        state, events = verify(db)
        n = db.execute("SELECT MAX(seq) FROM batch").fetchone()[0]
        start = random.Random(seed).randrange(1, n)
        if digest(resume(db, start)) != digest(state):
            raise ValueError(f"seed={seed} 检查点 {start} 恢复不一致")
        return Counter(e["kind"] for e in events)


def main():
    runs, fuzz = Counter(), Counter()
    for seed in range(100):
        runs.update(_run(seed, _exercise(seed)))
        fuzz.update(_run(seed, _fuzz(seed)))
        if (seed + 1) % 20 == 0:
            print(f"{seed + 1}/100 个种子通过", flush=True)
    if runs["day"] != 3000 or not fuzz["rejected"]:
        raise ValueError("未覆盖规定的天数或非法输入")
    print(f"100 × 30 世界日 · 取水 {runs['collect']} · 浇水 {runs['water']} · 履约 {runs['fulfilled']}")
    print(f"另测 10000 条随机命令 · 拒绝 {fuzz['rejected']} 条")
    print("200 组事件重建、输入回放、随机检查点恢复和独立账本核对全部通过")


if __name__ == "__main__":
    main()
