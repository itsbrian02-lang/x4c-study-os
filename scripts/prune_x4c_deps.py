"""PlatformIO build middleware for X4C envs to drop unused upstream source files.

Excludes:
  - Non-X4C FreeInkDisplay panel drivers (keeps Ssd1677Driver, Uc8179Driver,
    Uc8279X4Driver, UcVcom, EpdBus, and FreeInkDisplay for all X4 Classic batches)
  - Unused NimBLE-Arduino Mesh stack sources (BLE HID page turner never uses Mesh)
  - Dessen RV32IM sandbox sources (disabled via -DCROSSPOINT_DESSEN_APPS=0 on X4C envs)
"""

from pathlib import Path

Import("env")

_X4C_ENVS = frozenset({"x4c", "x4c-gh_release", "x4c-gh_release_rc"})

_UNUSED_DISPLAY_DRIVERS = frozenset({
    "ed2208m5driver.cpp",
    "epdiydriver.cpp",
    "it8951driver.cpp",
    "lgfxepddriver.cpp",
    "m5officialdriver.cpp",
    "papermonodriver.cpp",
    "ssd2677driver.cpp",
    "uc8179e1001driver.cpp",
    "uc8253murphydriver.cpp",
    "uc8253x3driver.cpp",
    "uc8279driver.cpp",
    "uc8279ca4driver.cpp",
})

_SKIP_COUNTS = {"display": 0, "nimble_mesh": 0, "dessen": 0}


def _match_drop_category(raw_path):
    if not isinstance(raw_path, str):
        return None
    norm = raw_path.replace("\\", "/").lower()
    name = Path(norm).name
    if "/freeinkdisplay/" in norm and "/driver/" in norm and name in _UNUSED_DISPLAY_DRIVERS:
        return "display"
    if "/nimble-arduino/" in norm and "/nimble/host/mesh/" in norm:
        return "nimble_mesh"
    if "/dessen/" in norm and ("/freeink/" in norm or "/vm/" in norm):
        return "dessen"
    return None


def _extract_item_paths(item):
    paths = []
    if item is None:
        return paths
    if hasattr(item, "get_path"):
        p = item.get_path()
        if isinstance(p, str):
            paths.append(p)
    if hasattr(item, "sources") and item.sources:
        for src in item.sources:
            if hasattr(src, "get_path"):
                p = src.get_path()
                if isinstance(p, str):
                    paths.append(p)
    return paths


def _resolve_node_path(node):
    if node is None:
        return None
    paths = _extract_item_paths(node)
    if paths:
        return paths[0]
    if hasattr(node, "__len__") and not isinstance(node, (str, bytes)):
        for i in range(len(node)):
            sub_paths = _extract_item_paths(node[i])
            if sub_paths:
                return sub_paths[0]
    return None


def _item_drop_category(item):
    for raw_path in _extract_item_paths(item):
        cat = _match_drop_category(raw_path)
        if cat is not None:
            return cat
    return None


def _prune_x4c_node(node):
    if node is None:
        return None
    cat = _item_drop_category(node)
    if cat is not None:
        _SKIP_COUNTS[cat] += 1
        return None
    if hasattr(node, "__len__") and not hasattr(node, "get_path") and not isinstance(node, (str, bytes)):
        n = len(node)
        if n == 0:
            return node
        kept = []
        dropped_any = False
        for i in range(n):
            item = node[i]
            item_cat = _item_drop_category(item)
            if item_cat is not None:
                _SKIP_COUNTS[item_cat] += 1
                dropped_any = True
            else:
                kept.append(item)
        if not dropped_any:
            return node
        if not kept:
            return None
        try:
            return type(node)(kept)
        except TypeError:
            return kept
    return node


_pioenv = env.get("PIOENV")
if _pioenv in _X4C_ENVS:
    env.AddBuildMiddleware(_prune_x4c_node)
    print(f"prune_x4c_deps: active for [env:{_pioenv}] (drops non-X4C panel drivers, NimBLE Mesh, Dessen)")
