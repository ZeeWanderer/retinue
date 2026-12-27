"""Replace only the WebKit window in a private planner test installation."""
import json
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import adapter


def open_window(root, action, expected, path):
    directory = root.parent
    plan = json.loads((directory / "fixture.json").read_text())
    if "webkit" in plan:
        return adapter.browser(root, action, expected, path, site=f"http://127.0.0.1:{int(plan['webkit'])}")
    if action == "login" and plan.get("hold"):
        (directory / "opened").touch()
        time.sleep(30)
        raise SystemExit(1)
    if expected and expected != str(plan["account"]):
        return "expired"
    if not path:
        return json.dumps(dict(name="Sample", account=plan["account"]))
    return json.dumps(plan["responses"][path])


adapter.serve(open_window)
