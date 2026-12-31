#!/usr/bin/env python3
"""Exercise inline error dismissal with the production QML notice components."""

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
    with tempfile.TemporaryDirectory(prefix="betterflash-error-notice-test-") as directory:
        work = Path(directory)
        fixture = root / "tests" / "conflict_browser_qml"
        for name in ("AppButton.qml", "Theme.qml", "qmldir"):
            shutil.copy2(fixture / name, work / name)
        (work / "Theme.qml").write_text((work / "Theme.qml").read_text().replace(
            'readonly property color error:', 'readonly property string monoFont: "monospace"\n'
            '    readonly property string uiFont: "sans-serif"\n'
            '    readonly property color errorSurface: "#ffeeee"\n'
            '    readonly property color error:'))
        (work / "ReportTextEdit.qml").write_text("import QtQuick\nTextEdit {}\n")
        (work / "ErrorCopyButton.qml").write_text('import QtQuick.Controls\nButton { property string report: "" }\n')
        for name in ("ErrorBlock.qml", "GenerationErrorNotice.qml"):
            shutil.copy2(root / "qml" / name, work / name)
        shutil.copy2(root / "tests" / "error_notice_qml" / "tst_Interactions.qml", work)
        environment = os.environ.copy()
        environment.update(QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", XDG_CONFIG_HOME=str(work / "config"))
        return subprocess.run([runner_path(), "-input", str(work / "tst_Interactions.qml"), "-import", str(work)],
                              env=environment, check=False, timeout=60).returncode


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as failure:
        print(f"ERROR_NOTICE_GUI_TEST: Could not run inline error dismissal checks: {failure}", file=sys.stderr)
        raise SystemExit(1)
