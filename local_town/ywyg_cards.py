"""仅从本机 YWYG 网页镜像读取三个已放置角色的公开资料。"""

import json
import re
from http.client import HTTPConnection, HTTPException


_LIMIT = 16_384
_FIELDS = {"name": 16, "personality": 48, "dream": 48, "speaking_style": 48}


def _read_card(character_id: str) -> dict[str, str]:
    # 直连回环地址，不使用环境代理，也不跟随重定向。
    conn = HTTPConnection("127.0.0.1", 8080, timeout=3)
    try:
        conn.request("GET", f"/world/character/{character_id}")
        response = conn.getresponse()
        raw = response.read(_LIMIT + 1) if response.status == 200 else b""
    except (OSError, HTTPException) as exc:
        raise ConnectionError(f"请检查本机 YWYG 镜像服务（127.0.0.1:8080）。{exc}") from exc
    finally:
        conn.close()

    if response.status == 404:
        raise ValueError(f"找不到角色 {character_id}，请确认已放置、同步且角色卡可用。")
    if response.status != 200:
        raise ConnectionError(f"YWYG 镜像读取失败，HTTP {response.status}。")
    if len(raw) > _LIMIT:
        raise ValueError(f"角色 {character_id} 的资料过大。")
    try:
        data = json.loads(raw.decode("utf-8"))
    except (ValueError, RecursionError) as exc:
        raise ValueError(f"角色 {character_id} 的资料不是有效的 UTF-8 JSON。") from exc
    if not isinstance(data, dict):
        raise ValueError(f"角色 {character_id} 的资料应为 JSON 对象。")
    card = {}
    for field, limit in _FIELDS.items():
        value = data.get(field)
        if isinstance(value, str):
            clean = "".join(c for c in value if c.isprintable()).strip()[:limit].rstrip()
            if clean:
                card[field] = clean
    if "name" not in card:
        raise ValueError(f"角色 {character_id} 缺少可显示的名字。")
    return card


def load_cards(ids: list[str]) -> list[dict[str, str]]:
    if (not isinstance(ids, list) or len(ids) != 3
            or not all(isinstance(i, str) and re.fullmatch(r"[a-z0-9_]{1,32}", i) for i in ids)
            or len(set(ids)) != 3):
        raise ValueError("请提供三个互不相同的角色 ID，每个由 1 至 32 位小写字母、数字或下划线组成。")
    return [_read_card(i) for i in ids]
