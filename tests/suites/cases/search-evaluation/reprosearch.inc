#!/bin/bash
# verify reproducible search

set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "${SCRIPT_DIR}/../../../.."/tests/lib/uci.sh

init_test_env "${1:-}" "${2:-}" "reprosearch testing"

echo "reprosearch testing started"
mkdir -p "${ROOT_DIR}/.local/build/test-run"
tmp_dir=$(mktemp -d "${ROOT_DIR}/.local/build/test-run/reprosearch-XXXXXX")
fsx_add_exit_cleanup "rm -rf '${tmp_dir}'"

run_repro_nodes() {
  local idx="$1" nodes="$2"
  local log="${tmp_dir}/run-${idx}.log"
  if ! EXPECT_TIMEOUT=120 run_expect "$ENGINE" "$nodes" >"$log" 2>&1 <<EOF
$(expect_engine_setup)
 set timeout 30
 lassign [lrange \$argv 1 end] nodes

   send "uci\n"
   expect "uciok"

 send "ucinewgame\n"
 send "position startpos\n"
 send "go nodes \$nodes\n"
 expect "bestmove"

 send "position startpos moves e2e4 e7e6\n"
 send "go nodes \$nodes\n"
 expect "bestmove"

 send "ucinewgame\n"
 send "position startpos\n"
 send "go nodes \$nodes\n"
 expect "bestmove"

 send "position startpos moves e2e4 e7e6\n"
 send "go nodes \$nodes\n"
 expect "bestmove"

 send "quit\n"
 expect eof
EOF
  then
    echo "reprosearch failed for $nodes nodes:" >&2
    cat "$log" >&2
    return 1
  fi

  # Intermediate aspiration-window reports depend on elapsed wall time.
  # Compare the final node count of each search, preserving game order.
  if ! awk '
    /^info / {
      for (i = 1; i < NF; ++i)
        if ($i == "nodes") nodes = $(i + 1)
    }
    /^bestmove / { counts[++searches] = nodes; nodes = "" }
    END {
      if (searches != 4 || counts[1] == "" || counts[2] == "" ||
          counts[1] != counts[3] || counts[2] != counts[4]) exit 1
    }
  ' "$log"; then
    echo "reprosearch node mismatch for $nodes nodes:" >&2
    cat "$log" >&2
    return 1
  fi
}

# Repeat the same two-search game twice, with ucinewgame between games.
# For a given go-nodes limit, matching searches should have equal node counts.
max_jobs="${JOBS:-4}"
(( max_jobs > 8 )) && max_jobs=8
(( max_jobs < 1 )) && max_jobs=1
pids=()
running=0
status=0
for i in $(seq 1 20); do
  nodes=$((100*3**i/2**i))
  echo "reprosearch testing with $nodes nodes"
  run_repro_nodes "$i" "$nodes" &
  pids+=("$!")
  running=$((running + 1))
  if (( running >= max_jobs )); then
    wait -n || status=1
    running=$((running - 1))
  fi
done

for pid in "${pids[@]}"; do
  wait "$pid" || status=1
done
(( status == 0 ))

echo "reprosearch testing OK"
