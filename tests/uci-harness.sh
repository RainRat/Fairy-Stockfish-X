#!/usr/bin/env bash

set -euo pipefail

ROOT_DIR=$(cd "$(dirname "$0")/.." && pwd)
ENGINE=${1:-${ROOT_DIR}/src/stockfish-large}
VARIANTS=${2:-${ROOT_DIR}/src/variants.ini}
source "${ROOT_DIR}/tests/lib/uci.sh"

WORK_DIR="${ROOT_DIR}/.local/build/test-run/uci-harness-$$"
mkdir -p "$WORK_DIR"
cleanup() {
  if [[ -n "${FSX_UCI_WORKER_DIR:-}" ]]; then
    fsx_uci_worker_stop "$FSX_UCI_WORKER_DIR"
  fi
  rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() {
  echo "UCI harness regression failed: $*" >&2
  exit 1
}

cat > "$WORK_DIR/exit-after-ready" <<'MOCK'
#!/usr/bin/env bash
count_file="$FSX_MOCK_COUNT_FILE"
count=0
[[ ! -f "$count_file" ]] || read -r count < "$count_file"
count=$((count + 1))
printf '%s\n' "$count" > "$count_file"
while IFS= read -r line; do
  if [[ "$line" == isready ]]; then
    printf 'readyok\n'
    if (( count == 1 )); then
      exit 1
    fi
  fi
done
MOCK
chmod +x "$WORK_DIR/exit-after-ready"

cat > "$WORK_DIR/catalog-engine" <<'MOCK'
#!/usr/bin/env bash
variant_path=""
uci_count=0
while IFS= read -r line; do
  case "$line" in
    'setoption name VariantPath value '*) variant_path="${line#* value }" ;;
    uci)
      uci_count=$((uci_count + 1))
      if (( uci_count == 2 )); then
        printf 'option name UCI_Variant type combo default chess'
        while IFS= read -r variant; do
          printf ' var %s' "$variant"
        done < <(sed -n 's/^\[\([^]:]*\).*/\1/p' "$variant_path")
        printf '\n'
      fi
      printf 'uciok\n'
      ;;
    quit) exit 0 ;;
  esac
done
MOCK
chmod +x "$WORK_DIR/catalog-engine"

cat > "$WORK_DIR/chatty-engine" <<'MOCK'
#!/usr/bin/env bash
count_file="$FSX_MOCK_COUNT_FILE"
count=0
[[ ! -f "$count_file" ]] || read -r count < "$count_file"
count=$((count + 1))
printf '%s\n' "$count" > "$count_file"
while IFS= read -r line; do
  if [[ "$line" == isready ]]; then
    printf 'readyok\n'
  elif [[ "$line" == d ]]; then
    for ((i = 0; i < 100; ++i)); do
      printf 'info string still working\n'
      sleep 0.05
    done
  fi
done
MOCK
chmod +x "$WORK_DIR/chatty-engine"

# A worker that dies just after its initial readyok must time out the whole
# request and be retired. The next request must start another engine process.
export FSX_MOCK_COUNT_FILE="$WORK_DIR/worker-starts"
export FSX_UCI_WORKER_DIR="$WORK_DIR/worker"
mkdir -p "$FSX_UCI_WORKER_DIR"
start=$SECONDS
first_status=0
if timeout 5s bash -c '
  source "$1"
  UCI_TIMEOUT=1s run_uci_cmds "$2" "$3" chess "position startpos"
' _ "${ROOT_DIR}/tests/lib/uci.sh" "$WORK_DIR/exit-after-ready" "$VARIANTS" \
  >"$WORK_DIR/first.out" 2>&1; then
  first_status=0
else
  first_status=$?
fi
elapsed=$((SECONDS - start))
(( first_status == 124 && elapsed <= 3 )) \
  || fail "dead worker request status=${first_status}, elapsed=${elapsed}s"

second_status=0
if timeout 5s bash -c '
  source "$1"
  UCI_TIMEOUT=2s run_uci_cmds "$2" "$3" chess "position startpos"
' _ "${ROOT_DIR}/tests/lib/uci.sh" "$WORK_DIR/exit-after-ready" "$VARIANTS" \
  >"$WORK_DIR/second.out" 2>&1; then
  second_status=0
else
  second_status=$?
fi
(( second_status == 0 )) || fail "request after worker timeout failed (${second_status})"
[[ "$(<"$FSX_MOCK_COUNT_FILE")" == 2 ]] \
  || fail "expected a fresh worker after timeout"

# A request that times out while waiting for the worker lock must not stop
# or unlink the worker owned by the active request.
contention_dir="$WORK_DIR/contention-worker"
mkdir -p "$contention_dir"
contention_live_pid=""
sleep 30 &
contention_live_pid=$!
printf '%s\n' "$contention_live_pid" > "$contention_dir/pid"
printf 'other-request-key\n' > "$contention_dir/key"
mkfifo "$contention_dir/in.fifo" "$contention_dir/out.fifo"
: > "$contention_dir/err.file"
(
  exec 8>"$contention_dir/worker.lock"
  flock 8
  : > "$WORK_DIR/contention-locked"
  sleep 2
) &
contention_lock_holder=$!
for _ in $(seq 1 100); do
  [[ -f "$WORK_DIR/contention-locked" ]] && break
  sleep 0.02
done
[[ -f "$WORK_DIR/contention-locked" ]] || fail "lock contention setup timed out"
contention_status=0
FSX_UCI_WORKER_DIR="$contention_dir" UCI_TIMEOUT=0.5s \
  fsx_uci_run_persistent "$WORK_DIR/exit-after-ready" "$VARIANTS" chess "position startpos" \
  >"$WORK_DIR/contention.out" 2>&1 || contention_status=$?
(( contention_status == 124 )) \
  || fail "lock-contention request status=${contention_status}"
kill -0 "$contention_live_pid" 2>/dev/null \
  || fail "lock-contention timeout killed the active worker"
[[ "$(<"$contention_dir/pid")" == "$contention_live_pid" ]] \
  || fail "lock-contention timeout removed the active worker state"
kill "$contention_live_pid" 2>/dev/null || true
wait "$contention_live_pid" 2>/dev/null || true
wait "$contention_lock_holder" 2>/dev/null || true

# A timeout during an actual transaction must retire the worker under the
# lock and allow the next request to start a fresh worker.
export FSX_UCI_WORKER_DIR="$WORK_DIR/chatty-worker-state"
mkdir -p "$FSX_UCI_WORKER_DIR"
export FSX_MOCK_COUNT_FILE="$WORK_DIR/chatty-starts"
transaction_status=0
UCI_TIMEOUT=1s run_uci_cmds "$WORK_DIR/chatty-engine" "$VARIANTS" chess "d" \
  >"$WORK_DIR/transaction.out" 2>&1 || transaction_status=$?
(( transaction_status == 124 )) \
  || fail "chatty worker request status=${transaction_status}"
[[ ! -e "$FSX_UCI_WORKER_DIR/pid" && ! -e "$FSX_UCI_WORKER_DIR/out.fifo" ]] \
  || fail "timed-out transaction did not retire its worker"
transaction_retry_status=0
UCI_TIMEOUT=1s run_uci_cmds "$WORK_DIR/exit-after-ready" "$VARIANTS" chess "position startpos" \
  >"$WORK_DIR/transaction-retry.out" 2>&1 || transaction_retry_status=$?
(( transaction_retry_status == 0 )) \
  || fail "request after transaction timeout failed (${transaction_retry_status})"
[[ "$(<"$FSX_MOCK_COUNT_FILE")" == 2 ]] \
  || fail "expected a fresh worker after transaction timeout"
fsx_uci_worker_stop "$WORK_DIR/chatty-worker-state"
export FSX_UCI_WORKER_DIR="$WORK_DIR/worker"
export FSX_MOCK_COUNT_FILE="$WORK_DIR/worker-starts"

# Catalogs must track the INI contents both across shells (disk cache) and in
# one shell (associative-array cache), even when size and mtime are unchanged.
write_ini() {
  printf '[%s:chess]\ncustomPiece1 = a:W\n' "$1" > "$2"
  touch -t 202601010101 "$2"
}
assert_catalog_has() {
  local output="$1" variant="$2"
  grep -Fq "var ${variant}" <<< "$output" \
    || fail "catalog did not contain ${variant}"
}

disk_ini="$WORK_DIR/disk.ini"
disk_cache="$WORK_DIR/disk-cache"
mkdir -p "$disk_cache"
write_ini reviewaaa "$disk_ini"
old_size=$(wc -c < "$disk_ini")
old_out=$(FSX_UCI_CACHE_DIR="$disk_cache" bash -c '
  source "$1"
  fsx_variant_catalog "$2" "$3"
' _ "${ROOT_DIR}/tests/lib/uci.sh" "$WORK_DIR/catalog-engine" "$disk_ini")
assert_catalog_has "$old_out" reviewaaa
write_ini reviewbbb "$disk_ini"
[[ "$(wc -c < "$disk_ini")" == "$old_size" ]] || fail "INI fixtures differ in size"
new_out=$(FSX_UCI_CACHE_DIR="$disk_cache" bash -c '
  source "$1"
  fsx_variant_catalog "$2" "$3"
' _ "${ROOT_DIR}/tests/lib/uci.sh" "$WORK_DIR/catalog-engine" "$disk_ini")
assert_catalog_has "$new_out" reviewbbb

memory_ini="$WORK_DIR/memory.ini"
memory_cache="$WORK_DIR/memory-cache"
mkdir -p "$memory_cache"
write_ini reviewaaa "$memory_ini"
export FSX_UCI_CACHE_DIR="$memory_cache"
fsx_variant_listed_in_catalog "$WORK_DIR/catalog-engine" reviewaaa "$memory_ini" || fail "missing initial catalog entry"
write_ini reviewbbb "$memory_ini"
fsx_variant_listed_in_catalog "$WORK_DIR/catalog-engine" reviewbbb "$memory_ini" || fail "stale in-memory catalog"

# Replacing the engine at the same path must invalidate the in-memory catalog
# for every reader without re-sourcing the library.
replace_engine="$WORK_DIR/replace-engine"
replace_ini="$WORK_DIR/replace.ini"
printf '[alpha:chess]\n[beta:chess]\n' > "$replace_ini"
cat > "$replace_engine" <<'MOCK'
#!/usr/bin/env bash
while IFS= read -r line; do
  case "$line" in
    uci)
      printf 'option name UCI_Variant type combo default alpha var alpha\n'
      printf 'uciok\n'
      ;;
    quit) exit 0 ;;
  esac
done
MOCK
chmod +x "$replace_engine"
fsx_variant_catalog "$replace_engine" "$replace_ini" | grep -Fq 'var alpha' \
  || fail "initial engine catalog missing alpha"
fsx_variant_listed_in_catalog "$replace_engine" alpha "$replace_ini" \
  || fail "initial engine catalog did not list alpha"
( probe_variant_available "$replace_engine" alpha "$replace_ini" ) \
  || fail "initial probe rejected alpha"
cat > "$replace_engine" <<'MOCK'
#!/usr/bin/env bash
# Replaced with a larger script that lists a different variant.
while IFS= read -r line; do
  case "$line" in
    uci)
      printf 'option name UCI_Variant type combo default beta var beta\n'
      printf 'uciok\n'
      ;;
    quit) exit 0 ;;
  esac
done
MOCK
chmod +x "$replace_engine"
fsx_variant_catalog "$replace_engine" "$replace_ini" | grep -Fq 'var beta' \
  || fail "replaced engine catalog still stale"
fsx_variant_listed_in_catalog "$replace_engine" beta "$replace_ini" \
  || fail "replaced engine catalog did not list beta"
if fsx_variant_listed_in_catalog "$replace_engine" alpha "$replace_ini"; then
  fail "replaced engine catalog still lists removed alpha"
fi
( probe_variant_available "$replace_engine" beta "$replace_ini" ) \
  || fail "replaced probe rejected beta"
if ( probe_variant_available "$replace_engine" alpha "$replace_ini" ); then
  fail "replaced probe accepted removed alpha"
fi

# Keep both lookups in this shell so they share the metadata cache.
printf '[base:chess]\nmaxFile = j\n[child:base]\n' > "$memory_ini"
touch -t 202601010101 "$memory_ini"
fsx_variant_effective_limits "$memory_ini" child > "$WORK_DIR/limits"
[[ "$(<"$WORK_DIR/limits")" == "9 7" ]] || fail "missing inherited file limit"
printf '[base:chess]\nmaxRank = 9\n[child:base]\n' > "$memory_ini"
touch -t 202601010101 "$memory_ini"
fsx_variant_effective_limits "$memory_ini" child > "$WORK_DIR/limits"
[[ "$(<"$WORK_DIR/limits")" == "7 8" ]] || fail "stale inherited board limits"

# Locale-sensitive classes must match the engine's ASCII command tokenizer.
ascii_cmds=$'position startpos\ngo perft 1'
tab_cmds=$'position startpos\ngo\tperft 1'
unicode_cmds=$'position startpos\ngo\u2003perft 1'
fsx_uci_cmds_are_stateless "$ascii_cmds" || fail "ASCII perft was not classified as stateless"
fsx_uci_cmds_are_stateless "$tab_cmds" || fail "tab-separated perft was not classified as stateless"
if fsx_uci_cmds_are_stateless "$unicode_cmds"; then
  fail "Unicode whitespace was classified as engine whitespace"
fi
for depth in 0 000 2147483648 99999999999999999999; do
  if fsx_uci_cmds_are_stateless $'position startpos\ngo perft '"$depth"; then
    fail "perft $depth would leave the worker waiting for a node count"
  fi
done
unicode_status=0
unicode_out=$(UCI_TIMEOUT=15s run_uci_cmds "$ENGINE" "$VARIANTS" chess \
  "$unicode_cmds" 2>&1) || unicode_status=$?
(( unicode_status == 0 )) || fail "Unicode whitespace one-shot request failed (${unicode_status})"
grep -Fq 'Unknown command' <<< "$unicode_out" \
  || fail "Unicode whitespace was not passed to the engine's normal error path"

echo "UCI harness regressions passed"
