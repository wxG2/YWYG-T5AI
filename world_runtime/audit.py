"""Independently reconstruct physical and social facts from the P0a event log."""

from host.world_web import COLS


def _require(condition, message):
    if not condition:
        raise ValueError(message)


def _adjacent(a, b):
    y, x = divmod(a, COLS)
    row, col = divmod(b, COLS)
    return abs(y - row) + abs(x - col) == 1


def check(state, events):
    """Verify the complete event stream without running the command handler."""
    try:
        _rebuild(state, events)
    except (KeyError, TypeError, IndexError, AttributeError) as error:
        raise ValueError(f"Malformed audit input: {error}") from error


def _rebuild(state, events):
    layout = state["layout"]
    walkable = {i for i, tile in enumerate(layout["terrain"]) if tile in ".p"} - set(layout["blocked"])
    cells = dict(layout["spawns"])
    _require(len(cells) == len(set(cells.values())) == 3 and set(cells.values()) <= walkable,
             "Invalid initial positions")
    drops = {"d1": "@source"}
    promises, pending, actions = {}, {}, set()
    minute = 0

    for event in events:
        at, kind = event["at"], event["kind"]
        _require(type(at) is int and minute <= at <= state["minute"], "Invalid event time")
        minute = at
        actor = event.get("actor")
        if kind == "step":
            cell = event["cell"]
            _require(cell in walkable and cell not in cells.values() and _adjacent(cells[actor], cell),
                     "Invalid step or collision")
            cells[actor] = cell
        elif kind == "refill":
            drop = event["drop"]
            _require(drop not in drops and list(drops.values()).count("@source") < 2, "Invalid refill")
            drops[drop] = "@source"
        elif kind in ("collect", "water", "give"):
            drop, key = event["drop"], event["id"]
            owner = "@source" if kind == "collect" else actor
            _require(key not in actions and drops[drop] == owner, "Duplicate action or wrong owner")
            if kind == "give":
                dest = event["to"]
                near = cells[dest]
            else:
                dest = actor if kind == "collect" else "@used"
                near = layout["source" if kind == "collect" else "pot"]
            _require(_adjacent(cells[actor], near), "Resource action out of reach")
            _require(dest == "@used" or dest not in drops.values(), "Recipient full")
            drops[drop] = dest
            actions.add(key)
            if kind in ("give", "water"):
                matched = False
                for request, p in promises.items():
                    if p["status"] != "accepted" or p["task"] != kind or at > p["deadline"]:
                        continue
                    worker = actor == p["target"]
                    if kind == "give" and not (worker and dest == p["sender"]):
                        continue
                    _require(request not in pending, "Unresolved prior action")
                    matched = True
                    pending[request] = ("fulfilled" if worker else "superseded", key)
                _require(kind != "give" or matched, "Delivery without agreement")
        elif kind == "ask":
            key, target, task = event["id"], event["to"], event["task"]
            _require(key not in promises and task in ("give", "water") and event["deadline"] >= at
                     and _adjacent(cells[actor], cells[target]), "Invalid request")
            promises[key] = dict(sender=actor, target=target, task=task, deadline=event["deadline"],
                                 status="proposed", evidence=None)
        elif kind in ("accept", "decline", "expired", "fulfilled", "superseded"):
            key = event["promise"]
            p = promises[key]
            if kind == "expired":
                _require(p["status"] in ("proposed", "accepted") and at >= p["deadline"], "Invalid expiry")
                p["status"] = kind
            elif kind in ("accept", "decline"):
                _require(p["status"] == "proposed" and actor == p["target"] and at <= p["deadline"]
                         and _adjacent(cells[actor], cells[p["sender"]]), "Invalid response")
                p["status"] = "accepted" if kind == "accept" else "declined"
            else:
                _require(p["status"] == "accepted" and pending.pop(key, None) == (kind, event["evidence"]),
                         "Invalid promise evidence")
                p.update(status=kind, evidence=event["evidence"])

    _require(cells == {key: r["cell"] for key, r in state["residents"].items()}, "Position mismatch")
    _require(drops == state["drops"], "Water ledger mismatch")
    _require(not pending and promises == state["promises"], "Promise ledger mismatch")
    for p in promises.values():
        if p["status"] in ("proposed", "accepted"):
            _require(p["deadline"] > state["minute"], "Missing expiry")
