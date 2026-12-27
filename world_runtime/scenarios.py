"""Recorded input fixtures, deliberately separate from the world rules."""

from .engine import walkable
from .layout import neighbors


def demo(layout):
    lamp, bear, cup = layout["homes"]
    return [
        (0, [dict(id="trip1", actor=cup, kind="move_to", cell=94),
             dict(id="trip2", actor=bear, kind="move_to", cell=80)]),
        (40, [dict(id="help", actor=lamp, kind="ask", to=cup, task="give")]),
        (41, [dict(id="agree", actor=cup, kind="accept", promise="help")]),
        (42, [dict(id="draw1", actor=cup, kind="collect"),
              dict(id="draw2", actor=bear, kind="collect")]),
        (43, [dict(id="deliver", actor=cup, kind="give", to=lamp)]),
        (44, [dict(id="leave", actor=cup, kind="move_to", cell=109)]),
        (49, [dict(id="trip3", actor=lamp, kind="move_to", cell=84)]),
        (84, [dict(id="care1", actor=lamp, kind="water")]),
        (480, [dict(id="draw3", actor=bear, kind="collect")]),
        (481, [dict(id="trip4", actor=bear, kind="move_to", cell=100)]),
        (511, [dict(id="care2", actor=bear, kind="water")]),
        (1440, []),
    ]


def survey(layout):
    """Try the imported terrain without assuming that the demo coordinates are free."""
    free = walkable(layout)
    goals = [c for c in neighbors(layout["source"]) if c in free]
    moves = []
    for i, (actor, cell) in enumerate(layout["spawns"].items()):
        goal = goals[i % len(goals)]
        if goal != cell:
            moves.append(dict(id=f"trip{i}", actor=actor, kind="move_to", cell=goal))
    return [(0, moves),
            (360, [dict(id=f"draw{i}", actor=a, kind="collect") for i, a in enumerate(layout["spawns"])]),
            (1440, [])]
