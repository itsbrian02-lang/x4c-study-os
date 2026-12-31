"""Opt-in PlatformIO post: hook that routes X4C compiler calls through ccache.

Activated only when ``X4C_CCACHE_BIN`` points to an existing directory of
ccache masquerade symlinks (for example ``xtensa-esp32s3-elf-gcc`` and
``xtensa-esp32s3-elf-g++``). Local builds without ``X4C_CCACHE_BIN`` set are
completely unchanged.
"""

from __future__ import annotations

import os
from pathlib import Path
import sys
import tempfile


def _propagate_env(target_env, env_map: dict[str, str], resolved_dir: str) -> None:
    target_env.PrependENVPath("PATH", resolved_dir)
    proc_env = target_env.get("ENV") if hasattr(target_env, "get") else None
    if not isinstance(proc_env, dict):
        proc_env = {}
        target_env["ENV"] = proc_env
    for key, value in env_map.items():
        if key.startswith("CCACHE_"):
            proc_env[key] = value
    if "HOME" in env_map and "HOME" not in proc_env:
        proc_env["HOME"] = env_map["HOME"]


def activate_ccache(env, projenv=None, ccache_bin: str | None = None, environ=None) -> bool:
    """Prepend the ccache masquerade dir to PATH and propagate CCACHE_* env vars."""
    env_map = dict(os.environ if environ is None else environ)
    raw_dir = ccache_bin if ccache_bin is not None else env_map.get("X4C_CCACHE_BIN", "")
    bin_dir = raw_dir.strip()
    if not bin_dir:
        return False
    bin_path = Path(bin_dir)
    if not bin_path.is_dir():
        return False

    resolved = str(bin_path.resolve())
    _propagate_env(env, env_map, resolved)
    if projenv is not None:
        _propagate_env(projenv, env_map, resolved)
    return True


def _run_self_test() -> int:
    class _FakeEnv(dict):
        def __init__(self, initial_env: dict[str, str]):
            super().__init__()
            self["ENV"] = dict(initial_env)

        def PrependENVPath(self, key: str, value: str) -> None:
            cur = self["ENV"].get(key, "")
            self["ENV"][key] = f"{value}{os.pathsep}{cur}" if cur else value

    with tempfile.TemporaryDirectory() as td:
        missing = str(Path(td) / "does-not-exist")
        env_a = _FakeEnv({"PATH": "/usr/bin"})
        assert activate_ccache(env_a, environ={"PATH": "/usr/bin"}) is False
        assert env_a["ENV"]["PATH"] == "/usr/bin"
        assert not any(k.startswith("CCACHE_") for k in env_a["ENV"])

        assert activate_ccache(env_a, environ={"X4C_CCACHE_BIN": missing}) is False
        assert env_a["ENV"]["PATH"] == "/usr/bin"

        ccache_dir = Path(td) / "ccache-bin"
        ccache_dir.mkdir()
        resolved = str(ccache_dir.resolve())

        env_b = _FakeEnv({"PATH": "/usr/bin", "HOME": "/existing/home"})
        proj_b = _FakeEnv({"PATH": "/usr/local/bin"})
        sample_environ = {
            "X4C_CCACHE_BIN": str(ccache_dir),
            "CCACHE_DIR": "/tmp/ccache-cache",
            "CCACHE_COMPILERCHECK": "content",
            "CCACHE_MAXSIZE": "500M",
            "HOME": "/runner/home",
            "UNRELATED": "skip-me",
        }
        assert activate_ccache(env_b, proj_b, environ=sample_environ) is True
        assert env_b["ENV"]["PATH"] == f"{resolved}{os.pathsep}/usr/bin"
        assert proj_b["ENV"]["PATH"] == f"{resolved}{os.pathsep}/usr/local/bin"
        for target in (env_b, proj_b):
            assert target["ENV"]["CCACHE_DIR"] == "/tmp/ccache-cache"
            assert target["ENV"]["CCACHE_COMPILERCHECK"] == "content"
            assert target["ENV"]["CCACHE_MAXSIZE"] == "500M"
            assert "UNRELATED" not in target["ENV"]
        assert env_b["ENV"]["HOME"] == "/existing/home"
        assert proj_b["ENV"]["HOME"] == "/runner/home"

        # Handles projenv=None cleanly
        env_c = _FakeEnv({"PATH": ""})
        assert activate_ccache(env_c, None, ccache_bin=str(ccache_dir), environ={}) is True
        assert env_c["ENV"]["PATH"] == resolved

    print("USE_CCACHE SELF-TEST OK")
    return 0


if __name__ == "__main__" and "--self-test" in sys.argv:
    raise SystemExit(_run_self_test())
elif "Import" in globals():
    Import("env")  # noqa: F821 -- provided by PlatformIO
    try:
        Import("projenv")  # noqa: F821 -- provided by PlatformIO
    except Exception:
        projenv = None  # noqa: F811
    if activate_ccache(env, projenv):  # noqa: F821
        print(
            f"use_ccache: active via {os.environ.get('X4C_CCACHE_BIN')} "
            f"(CC={env.get('CC')}, CXX={env.get('CXX')})"  # noqa: F821
        )
