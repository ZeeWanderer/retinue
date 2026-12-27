"""Exercise the real CMake component installs without touching the running client."""
from pathlib import Path
import os
import shutil
import socket
import sqlite3
import struct
import subprocess
import sys
import tempfile


root = Path(__file__).resolve().parents[2]
build = Path(sys.argv[1])
mode, suffix = ("prod", "") if sys.argv[2] == "Release" else ("dev", "d")


def stage(target, success=True):
    result = subprocess.run([repo / "scripts/stage-clients", mode, target], capture_output=True, text=True)
    if (result.returncode == 0) != success:
        raise RuntimeError(f"unexpected {target} stage exit {result.returncode}: {result.stdout}{result.stderr}")


def check_preview(binary, scene, width, height):
    image = repo / f"{scene}.png"
    env = {**os.environ, f"{binary.name.upper()}_PREVIEW_SIZE": f"{width}x{height}"}
    subprocess.run([binary, "preview", "image", scene, image], env=env, check=True, timeout=15)
    with image.open("rb") as preview:
        header = preview.read(24)
    assert header.startswith(b"\x89PNG") and struct.unpack(">II", header[16:24]) == (width, height)


def check_wfcompanion():
    standalone = repo / "companion only"
    subprocess.run(["cmake", "--install", build, "--prefix", standalone, "--component", "wfcompanion"],
                   check=True, stdout=subprocess.DEVNULL, timeout=10)
    art = standalone / "share/retinue"
    warframe = art / "warframe"
    preview = warframe / "preview"
    fixtures = root / "test/wfcompanion/fixtures/relic-parts"
    parts = {"blueprint.png", "barrel.png", "receiver.png", "chassis.png", "neuroptics.png", "systems.png"}
    assert {path.name for path in preview.glob("*.png")} == parts
    for name in parts:
        assert (preview / name).read_bytes() == (fixtures / name).read_bytes(), name
    for name in parts | {"forma.png", "unvaulted.png"}:
        assert not (warframe / name).exists(), name
    assert not (art / "wfgui").exists()
    check_preview(standalone / "bin/wfcompanion", "relic-rewards", 1280, 720)


def check_completion(command, group, word, expected):
    script = completions / f"{command}.bash"
    result = subprocess.run(["bash", "--noprofile", "--norc", "-ec", """
        source "$1"
        registration=$(complete -p "$2")
        callback=${registration#* -F }
        COMP_WORDS=("$3" "$4" "$5")
        COMP_CWORD=2
        "${callback%% *}"
        printf '%s\\n' "${COMPREPLY[@]}"
    """, "test", script, command, repo / command, group, word],
                            text=True, check=True, stdout=subprocess.PIPE)
    assert expected in result.stdout.splitlines(), (command, result.stdout)


def check_installer():
    # Verify real unit files and imports, but never query or change host services.
    tools = repo / "tools"
    manager = tools / "systemctl"
    manager.write_text(r"""#!/bin/bash
set -eu
[[ $1 == --user ]]
shift
if [[ $1 != show ]]; then
    echo "$*" >>"$ACTIONS"
    if [[ -n ${FAIL_START:-} && ( $1 == start || $1 == enable && $2 == --now ) &&
          " $* " == *" retinue-daemon.service "* ]] &&
        grep -Fq "ExecStart=:\"$FAIL_START\" --activated " "$XDG_CONFIG_HOME/systemd/user/retinue-daemon.service"; then
        # The candidate can commit an edit before failing its readiness check.
        "$PYTHON" -c 'import sqlite3, sys
with sqlite3.connect(sys.argv[1]) as db:
    db.execute("UPDATE notification_filter SET type = ?", ("lith",))' "$XDG_DATA_HOME/retinue/daemon/state.db"
        echo "Job for retinue-daemon.service failed" >&2
        exit 1
    fi
elif [[ $2 == --property=StatusText ]]; then
    echo "${RELOAD_RESULT:-replaced}"
elif [[ $3 == retinue-daemon-dev.service ]]; then
    [[ ${DEV:-} != error ]] || exit 1
    echo "LoadState=${DEV:-not-found}"
    echo "ActiveState=${DEV_STATE:-inactive}"
    echo "UnitFileState=${DEV_ENABLED:-disabled}"
else
    echo LoadState=loaded
    if [[ $3 == retinue-daemon.socket ]]; then
        echo "ActiveState=${SOCKET_STATE:-${PROD_STATE:-inactive}}"
        echo "UnitFileState=${SOCKET_ENABLED:-enabled}"
    else
        echo "ActiveState=${PROD_STATE:-inactive}"
        echo "UnitFileState=${SERVICE_ENABLED:-enabled}"
    fi
    echo "FragmentPath=$XDG_CONFIG_HOME/systemd/user/$3"
    echo "NeedDaemonReload=${STALE:-no}"
fi
""")
    manager.chmod(0o700)
    check = tools / "pgrep"
    check.write_text("""#!/bin/bash
[[ $1 == -u && $2 == "$EUID" && $3 == -f ]] || exit 2
[[ -z ${PROBE_ERROR:-} ]] || exit 2
if [[ -n ${LATE_NODE:-} ]]; then
    [[ ! -e $LATE_NODE ]] || exit 0
    : >"$LATE_NODE"
fi
[[ ${NODE:-} =~ ${!#} ]]
""")
    check.chmod(0o700)
    profile = repo / "new profile"
    runtime = repo / "run"
    runtime.mkdir(mode=0o700)
    actions = repo / "actions"
    env = dict(HOME=str(profile), XDG_CONFIG_HOME=str(profile / "config"),
               XDG_DATA_HOME=str(profile / "data"), XDG_STATE_HOME=str(profile / "state"),
               XDG_RUNTIME_DIR=str(runtime), PATH=f"{tools}:{os.environ['PATH']}", ACTIONS=str(actions),
               PYTHON=sys.executable)

    def install(error=None, *, at=prefix, **overrides):
        command = [at / "bin/retinue", "service", "install"]
        actions.write_text("")
        result = subprocess.run(command, cwd=repo, env=env | overrides, text=True, capture_output=True, timeout=15)
        if error:
            assert result.returncode != 0 and error in result.stderr, result
        else:
            assert result.returncode == 0, result
        return actions.read_text().splitlines()

    unit = profile / "config/systemd/user/retinue-daemon.service"
    store = profile / "data/retinue/daemon/state.db"
    source = profile / "config/retinue/games/warframe/notifications.json"
    source.parent.mkdir(parents=True)
    source.write_text('{"fissures":{"mode":"off","filters":[]}}')
    assert not install("cannot inspect", DEV="error")
    assert not install("stop and disable", DEV="loaded", DEV_STATE="active")
    assert not install("stop and disable", DEV="loaded", DEV_ENABLED="enabled")
    assert not install("activating", PROD_STATE="activating")
    assert not install("cannot verify the loaded", PROD_STATE="active")
    assert not install("cannot check for a detached", PROBE_ERROR="1")
    assert not install("legacy Retinue daemon running", NODE="beam.smp -sname retinue_daemon@localhost -extra")
    assert not install("legacy Retinue daemon running", LATE_NODE=str(repo / "late"))
    with socket.socket(socket.AF_UNIX) as old:
        old.bind(str(runtime / "old.sock"))
        assert not install("legacy daemon socket", RETINUE_DAEMON_SOCKET=str(runtime / "old.sock"))
    assert not unit.exists() and not store.exists()
    legacy = '[Service]\nExecStart="/bin/false" foreground\n'
    unit.write_text(legacy)
    unit.with_suffix(".socket").write_text("[Socket]\nListenStream=%t/retinue/service-v1.sock\n")
    assert not install("unrecognized writer", PROD_STATE="active")
    assert "foreground" in unit.read_text() and not store.exists()

    source.write_text('{"fissures":{"mode":"session","filters":[{"type":"neo"}]}}')
    assert install(DEV="loaded", SERVICE_ENABLED="disabled", NODE="beam.smp -sname another@localhost") == [
        "daemon-reload", "enable --now retinue-daemon.socket retinue-daemon.service"]
    assert "--activated" in unit.read_text()
    assert f'"XDG_STATE_HOME={profile}/state"' in unit.read_text()
    assert f'"XDG_CACHE_HOME={profile}/.cache"' in unit.read_text()
    previous = store.stat().st_ino
    source.write_bytes(b"do not replay migration")
    assert install() == ["daemon-reload", "start retinue-daemon.socket retinue-daemon.service",
                         "enable retinue-daemon.socket retinue-daemon.service"]
    assert not install("cannot verify the loaded", PROD_STATE="active", STALE="yes")
    assert install(PROD_STATE="active") == [
        "reload retinue-daemon.service", "enable retinue-daemon.socket retinue-daemon.service"]
    assert install(PROD_STATE="active", SERVICE_ENABLED="disabled") == ["reload retinue-daemon.service"]
    for outcome in ("rejected", "resumed"):
        assert install("replacement not confirmed", PROD_STATE="active", RELOAD_RESULT=outcome) == [
            "reload retinue-daemon.service"]
    assert store.stat().st_ino == previous
    with sqlite3.connect(f"file:{store}?mode=ro", uri=True) as db:
        assert db.execute("SELECT type FROM notification_filter").fetchall() == [("neo",)]
    db.close()
    assert not list(unit.parent.glob("*.previous"))

    replacement = repo / "replacement prefix"
    (replacement / "bin").mkdir(parents=True)
    for name in ("retinue", "retinue-daemon"):
        (replacement / "bin" / name).hardlink_to(prefix / "bin" / name)
    (replacement / "libexec").symlink_to(prefix / "libexec")
    listener = unit.with_suffix(".socket")
    listener.write_text(listener.read_text() + "# previous socket\n")
    original = unit.read_bytes(), listener.read_bytes()
    switch = ["daemon-reload", "start retinue-daemon.socket retinue-daemon.service"]
    recover = ["stop retinue-daemon.socket retinue-daemon.service", "daemon-reload",
               "reset-failed retinue-daemon.socket retinue-daemon.service"]
    failed = "replacement failed; restored the previous units"
    candidate = str(replacement / "bin/retinue-daemon")
    assert install(failed, at=replacement, FAIL_START=candidate, PROD_STATE="active") == [
        "stop retinue-daemon.socket", "stop retinue-daemon.service", *switch, *recover,
        "start retinue-daemon.socket retinue-daemon.service"]
    assert (unit.read_bytes(), listener.read_bytes()) == original
    assert store.stat().st_ino == previous
    with sqlite3.connect(f"file:{store}?mode=ro", uri=True) as db:
        assert db.execute("SELECT type FROM notification_filter").fetchall() == [("lith",)]
    db.close()
    on_demand = dict(SERVICE_ENABLED="disabled", SOCKET_STATE="active")
    assert install(failed, at=replacement, FAIL_START=candidate, **on_demand) == [
        "stop retinue-daemon.socket", *switch, *recover, "start retinue-daemon.socket"]
    assert (unit.read_bytes(), listener.read_bytes()) == original
    assert install(failed, at=replacement, FAIL_START=candidate, SOCKET_ENABLED="disabled") == [*switch, *recover]
    assert (unit.read_bytes(), listener.read_bytes()) == original
    assert install(at=replacement, **on_demand) == ["stop retinue-daemon.socket", *switch]
    assert candidate in unit.read_text()

    # An existing store doesn't make legacy units safe to restart on failure.
    unit.write_text(legacy)
    listener.write_text("[Socket]\nListenStream=%t/retinue/old.sock\n")
    assert install("Job for retinue-daemon.service failed", SERVICE_ENABLED="disabled",
                   FAIL_START=str(prefix / "bin/retinue-daemon")) == [
        "daemon-reload", "enable --now retinue-daemon.socket retinue-daemon.service"]

    defaults = profile / ".local/share"
    defaults.parent.mkdir(exist_ok=True)
    defaults.symlink_to(repo / "shared data")
    defaults.resolve().mkdir()
    fallback = profile / ".config/retinue/games/warframe/notifications.json"
    fallback.parent.mkdir(parents=True)
    fallback.write_text('{"fissures":{"mode":"persistent","filters":[]}}')
    install(XDG_CONFIG_HOME="relative-config", XDG_DATA_HOME="relative-data",
            XDG_CACHE_HOME="relative-cache", XDG_STATE_HOME="relative-state")
    directory = defaults.resolve() / "retinue/daemon"
    effective = (profile / ".config/systemd/user/retinue-daemon.service").read_text()
    assert str(directory) in effective
    assert f'"XDG_STATE_HOME={profile}/.local/state"' in effective
    assert f'"XDG_CACHE_HOME={profile}/.cache"' in effective
    assert subprocess.check_output([prefix / "bin/retinue-daemon", "--check", directory]) == b"revision 1\n"
    assert not (repo / "relative-config").exists() and not (repo / "relative-data").exists()


with tempfile.TemporaryDirectory(dir=build) as directory:
    repo = Path(directory)
    check_wfcompanion()
    tree = repo / "_build/cxx" / sys.argv[2].lower()
    tree.parent.mkdir(parents=True)
    tree.symlink_to(build)
    for source in ("scripts/stage-clients", "scripts/lib/staging.sh", "tools/staging/exchange.c"):
        (repo / source).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / source, repo / source)

    prefix = repo / mode
    old_decoder = prefix / "share/licenses/oozextract/old.crate"
    old_decoder.parent.mkdir(parents=True)
    old_decoder.touch()
    (prefix / "BUILD_ID").touch()
    (prefix / "BUILD_FLAVOR").touch()
    completions = prefix / "share/bash-completion/completions"
    completions.mkdir(parents=True)
    for name in ("unrelated", "wfcli", "poe2clid", "arccli", "retinued", "retinue"):
        (completions / f"{name}.bash").write_text("obsolete")
    retired = repo / ("wfcli" + suffix)
    retired.symlink_to(Path(mode) / "bin/wfcli")
    (repo / ("arccli" + suffix)).symlink_to("unrelated")
    (repo / ("retinue" + suffix)).symlink_to("broken")
    stage("service")
    assert not retired.is_symlink()
    assert (repo / ("arccli" + suffix)).readlink() == Path("unrelated")
    assert (completions / "unrelated.bash").read_text() == "obsolete"
    for name in ("wfcli", "poe2clid", "arccli"):
        assert not (completions / f"{name}.bash").exists()
    assert (completions / "retinued.bash").exists() == bool(suffix)
    check_completion("retinue" + suffix, "warframe", "pla", "player")
    assert old_decoder.exists()
    assert not (prefix / "BUILD_ID").exists() and not (prefix / "BUILD_FLAVOR").exists()
    for name in ("retinue", "retinue-daemon"):
        assert (repo / (name + suffix)).samefile(prefix / "bin" / name)
        subprocess.run([repo / (name + suffix), "--version"], check=True, capture_output=True)
    assert (prefix / "share/retinue/games/warframe/overframe/window.py").is_file()
    if shutil.which("systemd-analyze"):
        check_installer()
    assert not (prefix / "bin/wfcompanion").exists()
    stage("wfcompanion")
    link = repo / ("wfcompanion" + suffix)
    inode = link.lstat().st_ino
    assert link.readlink() == Path(mode) / "bin/wfcompanion"
    assert not (prefix / "bin/retinue-inspect").exists()
    assert (prefix / "share/licenses/fonts/Roboto-LICENSE.txt").is_file()
    bridge = prefix / "libexec/wfcompanion-debug-output.exe"
    assert bridge.read_bytes() == (build / "libexec/wfcompanion-debug-output.exe").read_bytes()
    bridge.unlink()
    (prefix / "other").touch()
    stage("inspect")
    assert bridge.read_bytes() == (build / "libexec/wfcompanion-debug-output.exe").read_bytes()
    assert (prefix / "bin/wfinspect").readlink() == Path("retinue-inspect")
    for name in ("retinue-inspect", "wfinspect"):
        check_completion(name + suffix, "daemon", "sub", "subscribe")
    assert (prefix / "other").exists() and old_decoder.exists()
    extension = prefix / "share/retinue/games/poe2/market-alerts"
    assert not extension.exists()
    stage("poe2companion")
    art = prefix / "share/retinue"
    frames = art / "poe2/frames"
    assert (frames / "refresh.svg").is_file()
    assert not (frames / "refresh.png").exists()
    assert (frames / "rare-left.png").is_file()
    for name in ("manifest.json", "background.js", "watch.js"):
        assert (extension / name).read_bytes() == (root / "tools/poe2-live/extension" / name).read_bytes()
    (extension / "background.js").unlink()
    (repo / ("retinue-daemon" + suffix)).unlink()

    stale = (art / "warframe/barrel.png", art / "wfgui/ui/mastery_relics.png", frames / "refresh.png")
    unrelated = (frames / "rare-left.png").read_bytes()
    for path in stale:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"obsolete")
        path.with_name("unrelated.png").write_bytes(unrelated)
    stage("clients")
    for path in stale:
        assert not path.exists(), path
        assert path.with_name("unrelated.png").read_bytes() == unrelated, path
    assert (frames / "refresh.svg").is_file()
    assert (frames / "rare-left.png").is_file()
    assert (extension / "background.js").read_bytes() == (root / "tools/poe2-live/extension/background.js").read_bytes()
    assert link.lstat().st_ino == inode
    assert (prefix / "other").exists()
    assert not old_decoder.exists()
    for name in ("wf-luau-decompiler/LICENSE.txt", "unoodle/copyright", "fonts/Roboto-LICENSE.txt",
                 "fonts/Fontin-NOTICE.txt", "wfgui/Lucide-LICENSE.txt"):
        assert (prefix / "share/licenses" / name).stat().st_size > 0
    assert len(list((prefix / "share/licenses/unoodle").glob("oozextract-*.crate"))) == 1
    for name in ("arccompanion", "wfcompanion", "wfgui", "poe2companion", "retinue-inspect", "wfinspect", "wf-luau-decompiler",
                 "retinue", "retinue-daemon"):
        assert (repo / (name + suffix)).samefile(prefix / "bin" / name)

    check_preview(prefix / "bin/poe2companion", "profiles", 640, 480)

    # A broken new executable must not replace the previous working prefix.
    tree.unlink()
    tree.mkdir()
    (tree / "cmake_install.cmake").write_text(
        'file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/bin" TYPE PROGRAM FILES "/bin/false" RENAME retinue)\n')
    cli = prefix / "bin/retinue"
    before = cli.stat()
    stage("service", success=False)
    assert cli.stat().st_ino == before.st_ino
    check_completion("retinue" + suffix, "warframe", "pla", "player")
    (tree / "cmake_install.cmake").write_text(
        'file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/bin" TYPE PROGRAM FILES "/bin/false" RENAME wfcompanion)\n')
    before = link.stat()
    stage("wfcompanion", success=False)
    assert link.stat().st_ino == before.st_ino
    assert (prefix / "other").exists()
