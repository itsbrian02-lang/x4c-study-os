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


def _resolve_node_path(node):
    if node is None:
        return None
    if hasattr(node, "get_path"):
        return node.get_path()
    if hasattr(node, "__len__") and len(node) > 0:
        first = node[0]
        if hasattr(first, "sources") and first.sources and hasattr(first.sources[0], "get_path"):
            return first.sources[0].get_path()
        if hasattr(first, "get_path"):
            return first.get_path()
    return None


def _prune_x4c_node(node):
    if node is None:
        return None
    raw_path = _resolve_node_path(node)
    if not isinstance(raw_path, str):
        return node
    norm = raw_path.replace("\\", "/").lower()
    name = Path(norm).name
    if "/freeinkdisplay/" in norm and "/driver/" in norm and name in _UNUSED_DISPLAY_DRIVERS:
        _SKIP_COUNTS["display"] += 1
        return None
    if "/nimble-arduino/" in norm and "/nimble/host/mesh/" in norm:
        _SKIP_COUNTS["nimble_mesh"] += 1
        return None
    if "/dessen/" in norm and ("/freeink/" in norm or "/vm/" in norm):
        _SKIP_COUNTS["dessen"] += 1
        return None
    return node


_pioenv = env.get("PIOENV")
if _pioenv in _X4C_ENVS:
    env.AddBuildMiddleware(_prune_x4c_node)
    print(f"prune_x4c_deps: active for [env:{_pioenv}] (drops non-X4C panel drivers, NimBLE Mesh, Dessen)")
