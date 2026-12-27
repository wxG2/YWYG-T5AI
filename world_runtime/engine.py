"""P0a rules. Only apply_event mutates the world, including during replay."""

from hashlib import sha256

from .layout import neighbors, path


def initial_state(layout, seed):
    return {
        "rules": 1, "layout": layout, "minute": 0, "seed": seed,
        "residents": {who: {"cell": cell, "energy": 8, "due": None, "route": [], "misses": 0}
                      for who, cell in layout["spawns"].items()},
        "drops": {"d1": "@source"}, "wet": 1, "samples": 0, "leaves": 0, "promises": {},
    }


def apply_event(state, event):
    at = state["minute"] = event["at"]
    actor = event.get("actor")
    person = state["residents"].get(actor)
    drops, promises = state["drops"], state["promises"]
    kind = event["kind"]
    if kind in ("move_to", "collect", "water"):
        person["energy"] -= 1
    if kind == "move_to":
        person.update(route=event["route"], due=at + 5)
    elif kind == "step":
        route = person["route"][1:]
        person.update(cell=event["cell"], misses=0, route=route, due=at + 5 if route else None)
    elif kind == "blocked":
        person.update(misses=person["misses"] + 1, due=at + 5)
    elif kind == "reroute":
        person.update(route=event["route"], due=at + 5)
    elif kind == "stopped":
        person.update(route=[], due=None, misses=0)
    elif kind == "rest":
        person["due"] = at + 60
    elif kind == "rested":
        person.update(energy=min(10, person["energy"] + 3), due=None)
    elif kind == "refill":
        drops[event["drop"]] = "@source"
    elif kind == "collect":
        drops[event["drop"]] = actor
    elif kind == "give":
        drops[event["drop"]] = event["to"]
    elif kind == "water":
        drops[event["drop"]] = "@used"
        state["wet"] += 1
    elif kind == "decay":
        state["samples"] += int(state["wet"] > 0)
        state["wet"] = max(0, state["wet"] - 1)
    elif kind == "day":
        state["leaves"] += int(event["leaf"])
        state["samples"] = 0
    elif kind == "ask":
        promises[event["id"]] = {
            "sender": actor, "target": event["to"], "task": event["task"],
            "deadline": event["deadline"], "status": "proposed", "evidence": None,
        }
    elif kind in ("accept", "decline", "expired", "fulfilled", "superseded"):
        status = {"accept": "accepted", "decline": "declined"}.get(kind, kind)
        promises[event["promise"]].update(status=status, evidence=event.get("evidence"))
    elif kind not in ("wait", "rejected", "clock"):
        raise ValueError(f"未知事件 {kind}")


def walkable(layout):
    return {i for i, tile in enumerate(layout["terrain"]) if tile in ".p"} - set(layout["blocked"])


def _travel(state, at, emit):
    people = state["residents"]
    # Keep the original cells reserved until the next step, preventing swaps.
    occupied = {p["cell"] for p in people.values()}

    def priority(actor):
        tie = sha256(f"{state['seed']}/{at}/{actor}".encode()).digest()
        return -people[actor]["misses"], tie

    for actor in sorted((a for a, p in people.items() if p["due"] == at), key=priority):
        person = people[actor]
        route = person["route"]
        if not route:
            emit("rested", actor=actor)
        elif route[0] not in occupied:
            occupied.add(route[0])
            emit("step", actor=actor, cell=route[0])
        elif person["misses"] < 2:
            emit("blocked", actor=actor)
        else:
            alternative = path(person["cell"], route[-1], walkable(state["layout"]) - occupied)
            if alternative and person["misses"] == 2:
                emit("blocked", actor=actor)
                emit("reroute", actor=actor, route=alternative)
            else:
                emit("stopped", actor=actor)


def _command(state, cmd, emit, taken):
    people, promises = state["residents"], state["promises"]
    layout, drops = state["layout"], state["drops"]
    actor, kind = cmd.get("actor"), cmd.get("kind")
    cid = cmd["id"]

    def reject(reason):
        emit("rejected", id=cid, actor=actor if isinstance(actor, str) else None, reason=reason)

    fields = {"move_to": {"cell"}, "ask": {"to", "task"}, "give": {"to"},
              "accept": {"promise"}, "decline": {"promise"},
              "wait": set(), "rest": set(), "collect": set(), "water": set()}
    if (not isinstance(actor, str) or actor not in people or not isinstance(kind, str)
            or kind not in fields or set(cmd) != {"id", "actor", "kind"} | fields[kind]):
        return reject("INVALID_COMMAND")
    person = people[actor]
    if actor in taken or person["due"] is not None:
        return reject("BUSY")
    taken.add(actor)
    if not person["energy"] and kind in ("move_to", "collect", "water"):
        return reject("TIRED")

    nearby = neighbors(person["cell"])
    to = cmd.get("to")
    if kind in ("ask", "give"):
        if not isinstance(to, str) or to not in people or people[to]["cell"] not in nearby:
            return reject("NOT_NEAR")
    extra = {}
    if kind == "move_to":
        goal = cmd["cell"]
        if type(goal) is not int or goal not in walkable(layout) or goal == person["cell"]:
            return reject("INVALID_CELL")
        route = path(person["cell"], goal, walkable(layout))
        if not route:
            return reject("NO_PATH")
        extra["route"] = route
    elif kind == "ask":
        if cmd["task"] not in ("give", "water"):
            return reject("INVALID_TASK")
        if any(p["sender"] == actor and p["target"] == to and p["task"] == cmd["task"]
               and p["status"] in ("proposed", "accepted") for p in promises.values()):
            return reject("PENDING")
        extra["deadline"] = state["minute"] + 180
    elif kind in ("accept", "decline"):
        key = cmd["promise"]
        p = promises.get(key) if isinstance(key, str) else None
        if not p or p["status"] != "proposed" or p["target"] != actor:
            return reject("NO_REQUEST")
        if people[p["sender"]]["cell"] not in nearby:
            return reject("NOT_NEAR")
    elif kind == "collect":
        if layout["source"] not in nearby:
            return reject("NOT_NEAR")
        if actor in drops.values():
            return reject("FULL")
        stock = [d for d, owner in drops.items() if owner == "@source"]
        if not stock:
            return reject("OUT_OF_STOCK")
        extra["drop"] = min(stock, key=lambda d: int(d[1:]))
    elif kind in ("give", "water"):
        held = next((d for d, owner in drops.items() if owner == actor), None)
        if not held:
            return reject("EMPTY")
        extra["drop"] = held
        if kind == "water":
            if layout["pot"] not in nearby:
                return reject("NOT_NEAR")
            if state["wet"] >= 3:
                return reject("WET")
        else:
            if to in drops.values():
                return reject("FULL")
            if not any(p["sender"] == to and p["target"] == actor and p["task"] == "give"
                       and p["status"] == "accepted" for p in promises.values()):
                return reject("NO_CONSENT")
    emit(**cmd, **extra)
    if kind in ("give", "water"):
        for key, p in sorted(promises.items()):
            if p["status"] != "accepted" or p["task"] != kind:
                continue
            if kind == "give" and (p["sender"], p["target"]) != (to, actor):
                continue
            outcome = "fulfilled" if actor == p["target"] else "superseded"
            emit(outcome, promise=key, evidence=cid)


def advance(state, until, commands):
    """Advance to one input batch. Environment, travel, ordered commands, then deadlines."""
    events = []

    def emit(kind, **data):
        event = {"at": at, "kind": kind, **data}
        apply_event(state, event)
        events.append(event)

    now = state["minute"]
    if type(until) is not int or until < now:
        raise ValueError("世界分钟必须是非递减的整数")
    while True:
        active = sorted((p["deadline"], key) for key, p in state["promises"].items()
                        if p["status"] in ("proposed", "accepted"))
        timers = [p["due"] for p in state["residents"].values() if p["due"] is not None]
        at = min(until, (now // 360 + 1) * 360, (now // 480 + 1) * 480,
                 active[0][0] if active else until, *timers)
        if at > now and at % 480 == 0 and list(state["drops"].values()).count("@source") < 2:
            emit("refill", drop=f"d{len(state['drops']) + 1}")
        if at > now and at % 360 == 0:
            emit("decay")
            if at % 1440 == 0:
                emit("day", leaf=state["samples"] >= 3)
        if at in timers:
            _travel(state, at, emit)
        if at == until:
            if state["minute"] != at:
                emit("clock")
            taken = set()
            for cmd in commands:
                _command(state, cmd, emit, taken)
        for due, key in active:
            if due == at and state["promises"][key]["status"] in ("proposed", "accepted"):
                emit("expired", promise=key)
        if at == until:
            return events
        now = at
