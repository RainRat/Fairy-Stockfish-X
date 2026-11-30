#!/bin/bash

set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "${SCRIPT_DIR}/../../../../tests/lib/uci.sh"

init_test_env "${1:-}" "${2:-}" "xboard regression test"

run_xboard() {
  local commands="$1"
  run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   $commands
   send "quit\n"
   expect eof
EOF
}

echo "xboard regression tests started"

out=$(run_xboard $'expect "feature done=1"\nsend "level 40 x y\\n"\n')
echo "${out}" | grep -q "Error (bad level): level"

out=$(run_xboard $'expect "feature done=1"\nsend "level 40 5:xx z\\n"\n')
echo "${out}" | grep -q "Error (bad level): level"

out=$(run_xboard $'expect "feature done=1"\nsend "usermove\\n"\n')
echo "${out}" | grep -q "Error (bad usermove): usermove"

out=$(run_xboard $'expect "feature done=1"\nsend "sd -4\\n"\nsend "perft 0\\n"\n')
echo "${out}" | grep -q "Error (bad sd): sd"
echo "${out}" | grep -q "Error (bad perft): perft"

out=$(run_xboard $'expect "feature done=1"\nsend "time garbage\\n"\n')
echo "${out}" | grep -q "Error (bad time): time"

out=$(run_xboard $'expect "feature done=1"\nsend "otim garbage\\n"\n')
echo "${out}" | grep -q "Error (bad otim): otim"

out=$(run_xboard $'expect "feature done=1"\nsend "time\\n"\n')
echo "${out}" | grep -q "Error (bad time): time"

out=$(run_xboard $'expect "feature done=1"\nsend "otim\\n"\n')
echo "${out}" | grep -q "Error (bad otim): otim"

out=$(run_xboard $'expect "feature done=1"\nsend "time 100\\n"\nsend "otim 100\\n"\n')
if echo "${out}" | grep -q "Error (bad time)"; then
  echo "${out}"
  false
fi
if echo "${out}" | grep -q "Error (bad otim)"; then
  echo "${out}"
  false
fi

out=$(run_xboard $'expect "feature done=1"\nsend "option   Verbosity=2\\n"\n')
echo "${out}" | grep -q "feature done=1"

# XBoard's persistent position must be retargeted after `cores` recreates the
# thread pool, before the engine searches and applies its move.
out=$(run_xboard $'expect "feature done=1"\nsend "cores 2\\n"\nsend "sd 1\\n"\nsend "go\\n"\nexpect -re {move [a-h][1-8][a-h][1-8]}\n')
echo "${out}" | grep -Eq "move [a-h][1-8][a-h][1-8]"

out=$(run_xboard $'expect "feature done=1"\nsend "setboard not-a-fen\\n"\nexpect "Error (bad setboard): invalid FEN"\nsend "d\\n"\nexpect "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"\n')
echo "${out}" | grep -q "Error (bad setboard): invalid FEN"
echo "${out}" | grep -q "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"

out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant fischerandom\n"
   send "setboard 4k3/8/8/8/8/8/8/R3K2R w HA - 0 1\n"
   send "force\n"
   send "usermove O-O\n"
   send "d\n"
   expect "Fen: 4k3/8/8/8/8/8/8/R4RK1 b - - 1 1"
   send "setboard 4k3/8/8/8/8/8/8/R3K2R w HA - 0 1\n"
   send "usermove O-O-O\n"
   send "d\n"
   expect "Fen: 4k3/8/8/8/8/8/8/2KR3R b - - 1 1"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "Fen: 4k3/8/8/8/8/8/8/2KR3R b - - 1 1"

out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant isolation\n"
   send "setboard 2*3/2**2/*1p3/6/6/1****1/***P*1/**1*** b - - 17 9\n"
   send "usermove c6d6,d6f2\n"
   send "d\n"
   send "quit\n"
   expect eof
EOF
)
if echo "${out}" | grep -q "Illegal move: c6d6,d6f2"; then
  echo "${out}"
  false
fi
echo "${out}" | grep -q "Fen: 2\\*3/2\\*\\*2/\\*2p2/6/6/1\\*\\*\\*\\*1/\\*\\*\\*P\\*\\*/\\*\\*1\\*\\*\\* w - - 18 10"

out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "level 40 999999999999:59 999999999999\n"
   send "time 2147483647\n"
   send "otim 2147483647\n"
   send "st 2147483647\n"
   send "holding \\[R\\] \\[r\\] bQ\n"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "feature done=1"

out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant chess\n"
   send "setboard 4k3/8/8/8/8/8/8/4K3 w - - 100 51\n"
   send "go\n"
   expect "1/2-1/2 {Draw}"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "1/2-1/2 {Draw}"

out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant chess\n"
   send "sd 1\n"
   send "setboard 6k1/5Q2/6K1/8/8/8/8/8 w - - 100 51\n"
   send "go\n"
   expect "move "
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "move "
if echo "${out}" | grep -q "1/2-1/2 {Draw}"; then
  echo "${out}"
  false
fi

out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant chess\n"
   send "holding \\[R\\] \\[r\\] bQ\n"
   send "d\n"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w"
echo "${out}" | grep -q "Error (bad holding)"

out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant chess\n"
   send "setboard 4k3/8/8/8/8/8/8/4K3 w - - 0 1\n"
   send "holding \\[R\\] \\[r\\] bQ\n"
   expect "Error (bad holding)"
   send "d\n"
   expect "Fen: 4k3/8/8/8/8/8/8/4K3 w"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "Error (bad holding)"
echo "${out}" | grep -q "Fen: 4k3/8/8/8/8/8/8/4K3 w"

out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant chess\n"
   send "setboard 4k3/8/8/8/8/8/8/4K3 w - - 0 1\n"
   send "holding \\[R\\] \\[r\\]\n"
   expect "Error (bad holding)"
   send "d\n"
   expect "Fen: 4k3/8/8/8/8/8/8/4K3 w"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "Error (bad holding)"
echo "${out}" | grep -q "Fen: 4k3/8/8/8/8/8/8/4K3 w"

out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant crazyhouse\n"
   send "setboard rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[\\] w KQkq - 0 1\n"
   send "holding \\[Q\\] \\[\\] wP\n"
   send "d\n"
   expect -exact "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[P\\] w"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[P\\] w"
if echo "${out}" | grep -q "Error (bad holding)"; then
  echo "${out}"
  false
fi

# A missing closing bracket must not silently rebuild the pocket: the
# truncated input is rejected and the previous position is kept.
out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant crazyhouse\n"
   send "setboard rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[P\\] w KQkq - 0 1\n"
   send "holding \\[R\\] \\[r\n"
   expect "Error (bad holding)"
   send "d\n"
   expect -exact "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[P\\] w"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "Error (bad holding)"
echo "${out}" | grep -q "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[P\\] w"

out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant crazyhouse\n"
   send "setboard rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[P\\] w KQkq - 0 1\n"
   send "holding \\[R \\[r\\]\n"
   expect "Error (bad holding)"
   send "d\n"
   expect -exact "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[P\\] w"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "Error (bad holding)"
echo "${out}" | grep -q "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[P\\] w"

# XBoard option changes must not race a running search: the handler stops
# the search first and restarts it afterwards (upstream #1093). Analysis
# continues after the change instead of going silent.
out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "new\n"
   send "variant chess\n"
   send "sd 30\n"
   send "analyze\n"
   expect -re {[0-9]+ [0-9]+ [0-9]+ [0-9]+}
   send "option MultiPV=3\n"
   expect -re {[0-9]+ [0-9]+ [0-9]+ [0-9]+}
   send "exit\n"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -Eq "[0-9]+ [0-9]+ [0-9]+ [0-9]+"

# A search aborted by force must not be restarted by a later holding:
# the pending move is obsolete, so no move may be played in force mode.
out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "new\n"
   send "variant crazyhouse\n"
   send "setboard rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[P\\] w KQkq - 0 1\n"
   send "force\n"
   send "sd 30\n"
   send "go\n"
   after 300
   send "force\n"
   send "sd 2\n"
   send "holding \\[R\\] \\[r\\] bQ\n"
   set timeout 12
   expect {
     -re {move [a-h][1-8][a-h][1-8]} { puts "UNEXPECTED-MOVE-IN-FORCE-MODE"; exit 1 }
     timeout { puts "NO-MOVE-AS-EXPECTED" }
   }
   send "d\n"
   expect -exact "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[Pq\\] w KQkq - 0 1"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "NO-MOVE-AS-EXPECTED"
echo "${out}" | grep -q "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR\\[Pq\\] w KQkq - 0 1"

# Ponder synchronization stress: rapid hard/ponder search followed by ponder
# miss, lift, ponderhit, and stop/new transitions must not race or desync state.
out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant chess\n"
   send "hard\n"
   send "sd 2\n"
   send "setboard rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1\n"
   send "go\n"
   expect -re {move [a-h][1-8][a-h][1-8]}
   after 50
   send "lift e2\n"
   expect "highlight "
   send "usermove e2e3\n"
   expect -re {move [a-h][1-8][a-h][1-8]}
   after 50
   send "new\n"
   send "force\n"
   send "d\n"
   expect "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"

# Ponderhit followed by forced stop/new must preserve valid state and exit cleanly.
out=$(run_expect "$ENGINE" <<EOF
$(expect_engine_setup xboard)
   send "protover 2\n"
   expect "feature done=1"
   send "variant chess\n"
   send "hard\n"
   send "sd 2\n"
   send "setboard r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3\n"
   send "go\n"
   expect -re {move ([a-h][1-8][a-h][1-8])}
   expect -re {Hint: ([a-h][1-8][a-h][1-8])}
   set hint \$expect_out(1,string)
   send "usermove \$hint\n"
   expect -re {move [a-h][1-8][a-h][1-8]}
   send "force\n"
   send "d\n"
   expect "Fen: "
   send "quit\n"
   expect eof
EOF
)
echo "${out}" | grep -q "Hint: "
echo "${out}" | grep -q "Fen: "

# Pass-capable variants: bare setboard resets without "Fen is empty." stderr, and
# invalid setboard reports once without committing a pass or re-validating.
load_inline_variants <<'INI'
[pass-xboard:chess]
pass = true
INI
pass_err_file="${FSX_TMP_INI}.stderr"
fsx_add_exit_cleanup "rm -f '${pass_err_file}'"
pass_out=$(printf 'xboard\nprotover 2\noption VariantPath=%s\nvariant pass-xboard\nsetboard\nsetboard garbage\nd\nquit\n' "${FSX_TMP_INI}" | uci_timeout "${ENGINE}" 2>"${pass_err_file}")
pass_err=$(cat "${pass_err_file}")
echo "${pass_out}" | grep -q "Error (bad setboard): invalid FEN"
echo "${pass_out}" | grep -q "Fen: rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
assert_not_contains_literal "${pass_err}" "Fen is empty."
[[ $(grep -Fc "Invalid piece character: 'g'." <<<"${pass_err}") -eq 1 ]]

# Non-standard variants emit Betza strings for every configured piece. Custom
# royal and promoted types share that path; keep the emitted lines stable.
load_inline_variants <<'INI'
[piece-guard-prom:shogi]
INI
piece_out=$(printf 'xboard\nprotover 2\noption VariantPath=%s\nvariant piece-guard-prom\nd\nquit\n' "${FSX_TMP_INI}" | uci_timeout "${ENGINE}" 2>/dev/null)
echo "${piece_out}" | grep -Fxq 'piece K& K@9'
echo "${piece_out}" | grep -Fxq 'piece +P& WfF'

echo "xboard regression tests passed"
