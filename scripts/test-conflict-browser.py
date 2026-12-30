#!/usr/bin/env python3
"""Exercise conflict browser interactions with an isolated QML controller fixture."""

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile


def runner_path():
    configured = os.environ.get("QMLTESTRUNNER")
    if configured:
        path = shutil.which(configured)
        if path:
            return path
        raise RuntimeError(f"QMLTESTRUNNER={configured!r} is not executable. Set it to Qt 6's qmltestrunner.")
    path = shutil.which("qmltestrunner")
    if path:
        return path
    qtpaths = shutil.which("qtpaths6")
    if qtpaths:
        result = subprocess.run([qtpaths, "--query", "QT_INSTALL_BINS"], text=True, capture_output=True, check=False)
        if result.returncode == 0:
            candidate = Path(result.stdout.strip()) / "qmltestrunner"
            if candidate.is_file() and os.access(candidate, os.X_OK):
                return str(candidate)
        else:
            raise RuntimeError(f"qtpaths6 could not locate Qt tools: {result.stderr.strip()}. Set QMLTESTRUNNER.")
    raise RuntimeError("Qt 6 qmltestrunner was not found. Install Qt Quick Test or set QMLTESTRUNNER.")


def main():
    root = Path(__file__).resolve().parent.parent
    fixture = root / "tests" / "conflict_browser_qml"
    with tempfile.TemporaryDirectory(prefix="betterflash-conflict-test-") as directory:
        work = Path(directory)
        for source in fixture.iterdir():
            if source.is_file():
                shutil.copy2(source, work / source.name)
        for name in ("SyncConflictDialog.qml", "SyncConflictComparison.qml", "ResolutionPane.qml"):
            shutil.copy2(root / "qml" / name, work / name)
        environment = os.environ.copy()
        environment.update(QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", XDG_CONFIG_HOME=str(work / "config"))
        command = [runner_path(), "-input", str(work / "tst_Interactions.qml"), "-import", str(work)]
        return subprocess.run(command, env=environment, check=False, timeout=60).returncode


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as failure:
        print(f"CONFLICT_GUI_TEST: Could not run the isolated conflict browser test: {failure}", file=sys.stderr)
        raise SystemExit(1)
