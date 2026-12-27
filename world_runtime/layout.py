"""Copy static YWYG geography and three display names into an offline world."""

from collections import deque
from functools import lru_cache
from itertools import product

from host.character_store import (
    CHARACTER_DIR, MAX_CHARACTER_JSON_BYTES, find_character_json,
    is_valid_character_id, validate_character_json,
)
from host.world_web import CELL_COUNT, COLS, EDGE, ROWS, SLOT_COUNT


# Empty board from src/world_art.c. A regression test checks the offset and tiles.
DEMO_TERRAIN = "".join(".." + row + "..." for row in (
    ".HHH.....T", ".HHHp.WW..", ".HHHp.WWW.", "..ppp.WWW.", ".FFFF..W..",
    "T.....p...", "...p.ppp.T", "..pppp....", "T........T", "..........",
))
DEMO_NAMES = {"lamp": "小灯", "bear": "棉熊", "cup": "杯杯"}


@lru_cache(maxsize=CELL_COUNT)
def neighbors(cell):
    """Four-neighbors in row-major order, without wrapping at the edges."""
    if type(cell) is not int or not 0 <= cell < CELL_COUNT:
        raise ValueError("格号超出地图")
    return tuple(i for i in (cell - COLS, cell - 1, cell + 1, cell + COLS)
                 if 0 <= i < CELL_COUNT and abs(i % COLS - cell % COLS) <= 1)


def _parents(start, walkable, goal=None):
    parents = {start: None}
    todo = deque([start])
    while todo:
        cell = todo.popleft()
        if cell == goal:
            break
        for adjacent in neighbors(cell):
            if adjacent in walkable and adjacent not in parents:
                parents[adjacent] = cell
                todo.append(adjacent)
    return parents


def path(start, goal, walkable):
    """Shortest steps after start, including goal. The occupied start may be excluded."""
    parents = _parents(start, walkable, goal)
    if goal not in parents:
        return None
    route = []
    while goal != start:
        route.append(goal)
        goal = parents[goal]
    return route[::-1]


def _read_names(cards, character_dir, placed=None):
    if (not isinstance(cards, (tuple, list)) or len(cards) != 3
            or not all(map(is_valid_character_id, cards)) or len(set(cards)) != 3):
        raise ValueError("需要三个不同的合法角色 ID")
    if placed is not None and any(identity not in placed for identity in cards):
        raise ValueError("所选角色未在地图上放置")
    names = {}
    for identity in cards:
        file = find_character_json(character_dir, identity)
        try:
            if character_dir.is_symlink() or file.parent.is_symlink() or file.is_symlink() or not file.is_file():
                raise ValueError("角色包缺失或路径不安全")
            with file.open("rb") as stream:
                raw = stream.read(MAX_CHARACTER_JSON_BYTES + 1)
            name = validate_character_json(raw.decode("utf-8"), require_name=True)["name"].strip()
            if not name.isprintable():
                raise ValueError("名字含控制字符")
            names[identity] = name
        except (OSError, ValueError, RecursionError) as error:
            raise ValueError(f"本地角色包缺失或无效：{identity}") from error
    return names


def _arrange(terrain, occupied, homes, names):
    free = {i for i, tile in enumerate(terrain) if tile in ".p"} - occupied
    places = {i for i in free if terrain[i] == "."}

    def nearest(x, y):
        return sorted(places, key=lambda i: (abs(i % COLS - x) + abs(i // COLS - y), i))

    # Prefer the documented positions. Only the two virtual facilities may move.
    sources, pots = nearest(4, 5), nearest(10, 5)
    for source in sources:
        for pot in pots:
            if source == pot:
                continue
            walkable = free - {source, pot}
            if any(walkable.isdisjoint(neighbors(i)) for i in (source, pot)):
                continue
            doors = [[i for i in neighbors(home) if i in walkable] for home in homes.values()]
            spawns = next((cells for cells in product(*doors) if len(set(cells)) == 3), None)
            # Flood from ONE door. A union of three floods would mask islands.
            if spawns and len(_parents(spawns[0], walkable)) == len(walkable):
                return {
                    "terrain": terrain, "blocked": sorted(occupied | {source, pot}),
                    "homes": homes, "names": names, "spawns": dict(zip(homes, spawns)),
                    "source": source, "pot": pot,
                }
    raise ValueError(f"无法连通三个家门、水源和花盆，请检查占用格 {sorted(occupied)}")


def demo_layout(cards=None, character_dir=CHARACTER_DIR):
    names = DEMO_NAMES.copy() if cards is None else _read_names(cards, character_dir)
    homes = dict(zip(names, (108, 82, 115)))
    return _arrange(DEMO_TERRAIN, set(homes.values()), homes, names)


def import_layout(snapshot, cards=None, character_dir=CHARACTER_DIR):
    """Read a full /world/state capture, discarding images, player pose and private fields."""
    layout = snapshot.get("map") if isinstance(snapshot, dict) else None
    if not isinstance(layout, dict):
        raise ValueError("需要包含 map 的完整 /world/state 快照")
    terrain, cells, assets = (layout.get(k) for k in ("terrain", "cells", "assets"))
    if (any(type(layout.get(k)) is not int or layout[k] != n
            for k, n in (("cols", COLS), ("rows", ROWS), ("edge", EDGE)))
            or not isinstance(terrain, str) or len(terrain) != CELL_COUNT or set(terrain) - set(".pHFTW")
            or not isinstance(cells, list) or len(cells) != CELL_COUNT
            or any(type(s) is not int or not 0 <= s <= SLOT_COUNT for s in cells)
            or not isinstance(assets, dict)):
        raise ValueError("地图尺寸、地形或槽位无效")
    # WorldMirror uses integer slot keys, JSON uses decimal strings.
    slots = set(cells) - {0}
    if all(type(k) is int for k in assets) and set(assets) == slots:
        assets = {str(k): v for k, v in assets.items()}
    if set(assets) != {str(slot) for slot in slots}:
        raise ValueError("地图与素材槽位不一致")

    occupied, placed = set(), {}
    for i, slot in enumerate(cells):
        if not slot:
            continue
        occupied.add(i)
        asset = assets[str(slot)]
        identity = asset.get("character") if isinstance(asset, dict) else None
        if terrain[i] != "." or (identity != "" and not is_valid_character_id(identity)):
            raise ValueError(f"格 {i} 的地形或角色 ID 无效")
        if identity:
            if identity in placed:
                raise ValueError(f"重复放置角色：{identity}")
            placed[identity] = i

    if cards is None:
        if len(placed) != 3:
            raise ValueError(f"地图有 {len(placed)} 个带身份角色，请放置或指定三个")
        cards = list(placed)
    names = _read_names(cards, character_dir, placed)
    homes = {identity: placed[identity] for identity in names}
    return _arrange(terrain, occupied, homes, names)
