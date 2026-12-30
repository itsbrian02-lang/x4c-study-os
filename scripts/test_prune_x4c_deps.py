#!/usr/bin/env python3
"""Host unit tests for scripts/prune_x4c_deps.py build middleware."""

from __future__ import annotations

from pathlib import Path
import types


class _FakeSourceNode:
    def __init__(self, path: str):
        self._path = path

    def get_path(self) -> str:
        return self._path


class _FakeObjectNode:
    def __init__(self, sources: list[_FakeSourceNode]):
        self.sources = sources


class _FakeNodeList:
    def __init__(self, items: list):
        self._items = list(items)

    def __len__(self) -> int:
        return len(self._items)

    def __getitem__(self, idx: int):
        return self._items[idx]


class _FakeEnv:
    def __init__(self, pioenv: str):
        self._pioenv = pioenv
        self.middlewares = []

    def get(self, key: str, default=None):
        if key == "PIOENV":
            return self._pioenv
        return default

    def AddBuildMiddleware(self, fn):
        self.middlewares.append(fn)


def _load_module(pioenv: str):
    script_path = Path(__file__).resolve().parent / "prune_x4c_deps.py"
    source = script_path.read_text(encoding="utf-8")
    env = _FakeEnv(pioenv)
    ns = {
        "__name__": "prune_x4c_deps_test_instance",
        "__file__": str(script_path),
        "Import": lambda name: ns.setdefault(name, env),
    }
    exec(compile(source, str(script_path), "exec"), ns)
    return types.SimpleNamespace(**ns), env


def main() -> int:
    # 1. Middleware activates for all three X4C environments only.
    for active in ("x4c", "x4c-gh_release", "x4c-gh_release_rc"):
        _, env = _load_module(active)
        assert len(env.middlewares) == 1, f"expected middleware for {active}"
    for inactive in ("default", "x4pro", "gh_release", "sticky"):
        _, env = _load_module(inactive)
        assert len(env.middlewares) == 0, f"unexpected middleware for {inactive}"

    mod, env = _load_module("x4c")
    prune = env.middlewares[0]

    # 2. Explicit None handling.
    assert prune(None) is None
    assert mod._resolve_node_path(None) is None

    # 3. Empty NodeList passes through untouched.
    empty_list = _FakeNodeList([])
    assert prune(empty_list) is empty_list

    # 4. Real FreeInkDisplay/src/driver/ paths (dropped vs kept).
    base_dir = "freeink-sdk/libs/display/FreeInkDisplay/src/driver"
    dropped_names = [
        "Ed2208M5Driver.cpp",
        "EpdiyDriver.cpp",
        "It8951Driver.cpp",
        "LgfxEpdDriver.cpp",
        "M5OfficialDriver.cpp",
        "PaperMonoDriver.cpp",
        "Ssd2677Driver.cpp",
        "Uc8179E1001Driver.cpp",
        "Uc8253MurphyDriver.cpp",
        "Uc8253X3Driver.cpp",
        "Uc8279Driver.cpp",
        "Uc8279cA4Driver.cpp",
    ]
    for name in dropped_names:
        assert prune(_FakeSourceNode(f"{base_dir}/{name}")) is None, name
        win_path = f"{base_dir}/{name}".replace("/", "\\")
        assert prune(_FakeSourceNode(win_path)) is None, win_path

    kept_paths = [
        f"{base_dir}/Uc8279X4Driver.cpp",
        f"{base_dir}/Ssd1677Driver.cpp",
        f"{base_dir}/Uc8179Driver.cpp",
        f"{base_dir}/UcVcom.cpp",
        "freeink-sdk/libs/display/FreeInkDisplay/src/FreeInkDisplay.cpp",
        "freeink-sdk/libs/display/FreeInkDisplay/src/bus/EpdBus.cpp",
    ]
    for path in kept_paths:
        node = _FakeSourceNode(path)
        assert prune(node) is node, path

    # 5. NodeList wrapping direct source nodes.
    nl_drop = _FakeNodeList([_FakeSourceNode(f"{base_dir}/Ed2208M5Driver.cpp")])
    assert prune(nl_drop) is None
    nl_keep = _FakeNodeList([_FakeSourceNode(f"{base_dir}/Uc8279X4Driver.cpp")])
    assert prune(nl_keep) is nl_keep

    # 6. NodeList wrapping .o Object nodes with .sources.
    obj_drop = _FakeNodeList([_FakeObjectNode([_FakeSourceNode(f"{base_dir}/PaperMonoDriver.cpp")])])
    assert prune(obj_drop) is None
    obj_keep = _FakeNodeList([_FakeObjectNode([_FakeSourceNode(f"{base_dir}/Uc8279X4Driver.cpp")])])
    assert prune(obj_keep) is obj_keep

    # 7. NimBLE Mesh and Dessen pruning vs kept NimBLE HID host.
    assert prune(_FakeSourceNode(".pio/libdeps/x4c/NimBLE-Arduino/src/nimble/nimble/host/mesh/src/net.c")) is None
    nimble_gap = _FakeSourceNode(".pio/libdeps/x4c/NimBLE-Arduino/src/nimble/nimble/host/src/ble_gap.c")
    assert prune(nimble_gap) is nimble_gap
    assert prune(_FakeSourceNode("/workspace/dessen/vm/rv32im.cpp")) is None
    assert prune(_FakeSourceNode(".pio/libdeps/x4c/Dessen/freeink/dessen_app.cpp")) is None

    # 8. Mixed keep/drop fixtures (NodeList and multi-source Object nodes).
    keep_drv = _FakeSourceNode(f"{base_dir}/Uc8279X4Driver.cpp")
    drop_drv = _FakeSourceNode(f"{base_dir}/Ed2208M5Driver.cpp")
    keep_bus = _FakeSourceNode("freeink-sdk/libs/display/FreeInkDisplay/src/bus/EpdBus.cpp")
    mixed_nl = _FakeNodeList([keep_drv, drop_drv, keep_bus])
    filtered = prune(mixed_nl)
    assert filtered is not None and len(filtered) == 2
    assert filtered[0] is keep_drv and filtered[1] is keep_bus

    # Mixed NodeList containing explicit None alongside kept and dropped nodes.
    mixed_with_none = _FakeNodeList([None, keep_drv, drop_drv])
    filtered_none = prune(mixed_with_none)
    assert filtered_none is not None and len(filtered_none) == 2
    assert filtered_none[0] is None and filtered_none[1] is keep_drv

    # Single Object node whose second source (index 1, not 0) is dropped.
    multi_src_obj_drop = _FakeObjectNode([keep_bus, drop_drv])
    assert prune(multi_src_obj_drop) is None
    mixed_obj_nl = _FakeNodeList([
        _FakeObjectNode([keep_bus, keep_drv]),
        _FakeObjectNode([keep_bus, drop_drv]),
    ])
    filtered_obj_nl = prune(mixed_obj_nl)
    assert filtered_obj_nl is not None and len(filtered_obj_nl) == 1
    assert filtered_obj_nl[0].sources == [keep_bus, keep_drv]

    # All-dropped multi-entry NodeList returns None.
    all_drop_nl = _FakeNodeList([
        _FakeSourceNode(f"{base_dir}/Ed2208M5Driver.cpp"),
        _FakeSourceNode("/workspace/dessen/vm/rv32im.cpp"),
    ])
    assert prune(all_drop_nl) is None

    # 9. Plural /drivers/ path must NOT accidentally match real singular /driver/.
    plural_node = _FakeSourceNode("freeink-sdk/libs/display/FreeInkDisplay/src/drivers/Ed2208M5Driver.cpp")
    assert prune(plural_node) is plural_node

    print(
        f"PRUNE_X4C_DEPS TEST OK: dropped {len(dropped_names)}x2 drivers + NodeList + .o sources "
        "+ mixed keep/drop fixtures + NimBLE Mesh + Dessen; kept Uc8279X4Driver/Ssd1677/Uc8179/None/empty NodeList"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
