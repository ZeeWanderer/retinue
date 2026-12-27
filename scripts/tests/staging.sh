#!/usr/bin/env bash
# shellcheck disable=SC2016 # Generated script variables expand when the fixtures run.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
script="$root/scripts/tests/staging.sh"
source "$root/scripts/lib/staging.sh"

if [[ "${1:-}" == writer ]]; then
    destination="$2"
    marker="$3"
    mode="${4:-success}"
    gate="${5:-}"
    [[ -z "$gate" ]] || touch "$gate/$marker.started"
    stage_begin "$destination"
    mkdir -p "$stage/bin"
    printf '%s\n' "$marker" > "$stage/bin/$marker"
    case "$mode" in
        fail) exit 17 ;;
        pause)
            touch "$gate/$marker.ready"
            while [[ ! -e "$gate/release" ]]; do sleep 0.02; done
            ;;
    esac
    stage_commit
    exit
fi

mkdir -p "$root/_build"
fixture="$(mktemp -d "$root/_build/staging-test.XXXXXX")"
foreign=""
pids=()
cleanup() {
    for pid in "${pids[@]}"; do kill "$pid" 2>/dev/null || true; done
    for pid in "${pids[@]}"; do wait "$pid" 2>/dev/null || true; done
    rm -rf "$fixture"
    [[ -z "$foreign" ]] || rm -rf "$foreign"
}
trap cleanup EXIT
fail() { printf 'staging: %s\n' "$*" >&2; exit 1; }
await_file() {
    for _ in {1..250}; do
        [[ ! -e "$1" ]] || return 0
        sleep 0.02
    done
    fail "timed out waiting for $1"
}

prefix="$fixture/install"
bash "$script" writer "$prefix" first
[[ "$(< "$prefix/bin/first")" == first ]] || fail 'first installation failed'
[[ "$(stat -c %a "$prefix")" == 755 ]] || fail 'new prefix is not traversable by installed users'
printf 'untouched\n' > "$prefix/sentinel"
if bash "$script" writer "$prefix" failed fail; then fail 'injected failure succeeded'; fi
[[ ! -e "$prefix/bin/failed" && -f "$prefix/bin/first" ]] || fail 'failed stage changed installation'
[[ "$(< "$prefix/sentinel")" == untouched ]] || fail 'copy modified its source'

gate="$fixture/interruption"
mkdir "$gate"
bash "$script" writer "$prefix" interrupted pause "$gate" &
pids=("$!")
await_file "$gate/interrupted.ready"
[[ ! -e "$prefix/bin/interrupted" ]] || fail 'preparation became visible'
kill -TERM "${pids[0]}"
if wait "${pids[0]}"; then fail 'interrupted stage succeeded'; fi
pids=()
[[ -f "$prefix/bin/first" && ! -e "$prefix/bin/interrupted" ]] || fail 'interruption changed installation'

gate="$fixture/killed"
mkdir "$gate"
bash "$script" writer "$prefix" killed pause "$gate" &
pids=("$!")
await_file "$gate/killed.ready"
kill -KILL "${pids[0]}"
wait "${pids[0]}" 2>/dev/null || true
pids=()
[[ -f "$prefix/bin/first" && ! -e "$prefix/bin/killed" ]] || fail 'SIGKILL changed installation'
bash "$script" writer "$prefix" recovered
for temporary in "$fixture/.staging/install.tmp."*; do
    [[ ! -d "$temporary" ]] || fail 'abandoned preparation was not cleaned'
done

gate="$fixture/concurrent"
mkdir "$gate"
bash "$script" writer "$prefix" left pause "$gate" &
pids=("$!")
await_file "$gate/left.ready"
bash "$script" writer "$prefix" right success "$gate" &
pids+=("$!")
await_file "$gate/right.started"
[[ ! -e "$prefix/bin/left" && ! -e "$prefix/bin/right" ]] || fail 'concurrent writer bypassed lock'
touch "$gate/release"
for pid in "${pids[@]}"; do wait "$pid"; done
pids=()
[[ -f "$prefix/bin/left" && -f "$prefix/bin/right" ]] || fail 'concurrent writer lost another component'

ln -s "$prefix" "$fixture/linked-prefix"
bash "$script" writer "$fixture/linked-prefix" linked
[[ -L "$fixture/linked-prefix" && -f "$prefix/bin/linked" ]] || fail 'linked prefix was replaced'

repo="$fixture/repo"
mkdir -p "$repo/scripts/lib"
cp "$root/scripts/lib/staging.sh" "$repo/scripts/lib/"
printf 'local\n' > "$repo/local"
if (source "$repo/scripts/lib/staging.sh"; stage_links prod local); then fail 'accepted a local file as a link'; fi
[[ "$(< "$repo/local")" == local ]] || fail 'replaced local file'

if [[ -w /dev/shm && "$(stat -c %d /dev/shm)" != "$(stat -c %d "$fixture")" ]]; then
    foreign="$(mktemp -d /dev/shm/retinue-staging-test.XXXXXX)"
    printf 'foreign\n' > "$foreign/sentinel"
    if "$root/_build/tools/stage-exchange" "$foreign" "$prefix"; then
        fail 'cross-filesystem activation succeeded'
    fi
    [[ "$(< "$prefix/sentinel")" == untouched && -f "$foreign/sentinel" ]] || fail 'failed exchange damaged a tree'
fi

printf 'staging checks passed\n'
