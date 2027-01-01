#!/usr/bin/env python3
"""Verify menu touch gestures with the production menu components."""

from pathlib import Path
import os
import runpy
import shutil
import subprocess
import sys
import tempfile


def main():
    root = Path(__file__).resolve().parent.parent
    runner_path = runpy.run_path(str(root / "scripts" / "test-conflict-browser.py"))["runner_path"]
    with tempfile.TemporaryDirectory(prefix="betterflash-menu-touch-") as directory:
        work = Path(directory)
        fixture = root / "tests" / "conflict_browser_qml"
        for name in ("Theme.qml", "qmldir"):
            shutil.copy2(fixture / name, work / name)
        (work / "Theme.qml").write_text((work / "Theme.qml").read_text().replace(
            'readonly property color error:', 'readonly property string uiFont: "sans-serif"\n'
            '    readonly property color error:'))
        for name in ("AppMenu.qml", "AppMenuItem.qml", "Icon.qml"):
            shutil.copy2(root / "qml" / name, work / name)
        shutil.copy2(root / "tests" / "menu_touch_qml" / "tst_Interactions.qml", work)
        environment = os.environ.copy()
        environment.update(QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", XDG_CONFIG_HOME=str(work / "config"))
        return subprocess.run([runner_path(), "-input", str(work / "tst_Interactions.qml"), "-import", str(work)],
                              env=environment, check=False, timeout=60).returncode


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as failure:
        print(f"MENU_TOUCH_GUI_TEST: Could not run menu gesture checks: {failure}", file=sys.stderr)
        raise SystemExit(1)
