#!/bin/bash

# Detect project root directory relative to this script
UCI_LIB_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT_DIR=$(cd "${UCI_LIB_DIR}/../.." && pwd)
source "${UCI_LIB_DIR}/build-signature.sh"

fsx_error() {
  local test_name="$1"
  local line="$2"
  echo "${test_name} failed on line ${line}" >&2
  exit 1
}

fsx_test_skip() {
  local reason="$*"
  [[ -n "${reason}" ]] || reason="no reason provided"
  printf 'FSX_TEST_SKIP: %s\n' "${reason}" >&2
  exit 77
}

fsx_test_note_skip() {
  local reason="$*"
  [[ -n "${reason}" ]] || reason="no reason provided"
  printf 'FSX_TEST_PARTIAL_SKIP: %s\n' "${reason}" >&2
}

FSX_EXIT_CLEANUPS=()

fsx_run_exit_cleanups() {
  local status=$?
  local cleanup

  set +e
  for cleanup in "${FSX_EXIT_CLEANUPS[@]}"; do
    eval "${cleanup}"
  done

  return "${status}"
}

fsx_add_exit_cleanup() {
  local cleanup="${1:-}"

  if [[ -z "${cleanup}" ]]; then
    return
  fi

  if [[ ${#FSX_EXIT_CLEANUPS[@]} -eq 0 ]]; then
    trap fsx_run_exit_cleanups EXIT
  fi

  FSX_EXIT_CLEANUPS+=("${cleanup}")
}

setup_test_context() {
  local engine_arg="${1:-}"
  local variants_arg="${2:-}"
  local test_name="${3:-${BASH_SOURCE[1]##*/}}"

  if [[ -z "${SCRIPT_DIR:-}" ]]; then
    SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[1]}")" && pwd)
  fi
  if [[ -z "${ROOT_DIR:-}" ]]; then
    ROOT_DIR=$(cd "${SCRIPT_DIR}/.." && pwd)
  fi

  ENGINE="${ENGINE:-$(default_engine "${engine_arg}")}"
  VARIANTS="${VARIANTS:-$(default_variants "${variants_arg}")}"
  VARIANT_PATH="${VARIANTS}"
  export SCRIPT_DIR ROOT_DIR ENGINE VARIANTS VARIANT_PATH

  FSX_TEST_NAME="${test_name}"
  export FSX_TEST_NAME
  set -E
  trap 'fsx_error "${FSX_TEST_NAME}" "${LINENO}"' ERR
}

init_test_env() {
  setup_test_context "$@"
}

default_engine() {
  local custom_engine="${1:-}"
  if [[ -n "$custom_engine" ]]; then
    case "$custom_engine" in
      /*) echo "$custom_engine" ;;
      *) echo "${ROOT_DIR}/${custom_engine}" ;;
    esac
  elif [[ -x "${ROOT_DIR}/src/stockfish" ]]; then
    echo "${ROOT_DIR}/src/stockfish"
  else
    echo "${ROOT_DIR}/stockfish"
  fi
}

default_variants() {
  local custom_variants="${1:-}"
  if [[ -n "$custom_variants" ]]; then
    case "$custom_variants" in
      /*) echo "$custom_variants" ;;
      *) echo "${ROOT_DIR}/${custom_variants}" ;;
    esac
  else
    echo "${ROOT_DIR}/src/variants.ini"
  fi
}

assert_contains_literal() {
  local haystack="$1"
  local needle="$2"
  local context="${3:-contains}"

  if ! grep -Fq "$needle" <<<"$haystack"; then
    echo "expected output to ${context}: $needle" >&2
    echo "actual output:" >&2
    printf '%s\n' "$haystack" >&2
    return 1
  fi
}

assert_not_contains_literal() {
  local haystack="$1"
  local needle="$2"
  local context="${3:-not contain}"

  if grep -Fq "$needle" <<<"$haystack"; then
    echo "expected output to ${context}: $needle" >&2
    echo "actual output:" >&2
    printf '%s\n' "$haystack" >&2
    return 1
  fi
}

uci_timeout() {
  timeout "${UCI_TIMEOUT:-60s}" "$@"
}

fsx_uci_timeout_seconds() {
  local raw="${UCI_TIMEOUT:-60s}"
  case "$raw" in
    *m) echo $(( ${raw%m} * 60 )) ;;
    *s) echo "${raw%s}" ;;
    *[!0-9]*) echo 60 ;;
    *) echo "$raw" ;;
  esac
}

fsx_uci_file_stamp() {
  local path="$1"
  stat -c '%Y:%s' "$path" 2>/dev/null || stat -f '%m:%z' "$path" 2>/dev/null || echo "0:0"
}

fsx_uci_file_digest() {
  local path="$1"
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum < "$path" | awk '{print $1}'
  elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 < "$path" | awk '{print $1}'
  else
    cksum < "$path" | awk '{print $1 ":" $2}'
  fi
}

fsx_uci_worker_stop() {
  local wdir="${1:-${FSX_UCI_WORKER_DIR:-}}"
  [[ -n "$wdir" && -d "$wdir" ]] || return 0
  if [[ -f "${wdir}/pid" ]]; then
    local pid
    pid=$(<"${wdir}/pid")
    if [[ "$pid" =~ ^[0-9]+$ ]]; then
      kill "$pid" 2>/dev/null || true
    fi
  fi
  rm -f "${wdir}/pid" "${wdir}/key" "${wdir}/in.fifo" "${wdir}/out.fifo" "${wdir}/err.file"
}

fsx_uci_worker_cleanup() {
  local wdir="${FSX_UCI_WORKER_DIR:-}"
  [[ -n "$wdir" && -d "$wdir" ]] || return 0
  fsx_uci_worker_stop "$wdir"
  rm -rf "$wdir"
}

fsx_uci_cmds_are_stateless() {
  local LC_ALL=C
  local cmds="$1" line has_pos=0 seen_perft=0
  [[ "$cmds" != *$'\r'* ]] || return 1
  while IFS= read -r line || [[ -n "$line" ]]; do
    line="${line#"${line%%[![:space:]]*}"}"
    line="${line%"${line##*[![:space:]]}"}"
    [[ -z "$line" ]] && continue
    # Nothing may follow go perft because perft runs asynchronously on the search thread.
    (( seen_perft == 0 )) || return 1
    if [[ "$line" == position\ * ]]; then
      has_pos=1
    elif [[ "$line" == "d" ]]; then
      :
    # Only positive depths known to fit an int produce the worker's
    # "Nodes searched" marker. Leave all other inputs to a one-shot engine.
    elif [[ "$line" =~ ^go[[:space:]]+perft[[:space:]]+0*[1-9][0-9]{0,8}$ ]]; then
      seen_perft=1
    elif [[ "$line" == "isready" ]]; then
      :
    else
      return 1
    fi
  done <<< "$cmds"
  (( has_pos == 1 ))
}

fsx_uci_filter_stderr() {
  if [[ "${FSX_SHOW_VARIANT_LOAD_SUMMARIES:-0}" == 1 \
      || "${FSX_QUIET_VARIANT_LOAD_SUMMARIES:-0}" != 1 ]]; then
    cat >&2
  else
    sed \
      -e '/^\[[0-9][0-9]*\] variants skipped because of board size limits/d' \
      -e '/^\[[0-9][0-9]*\] variant templates not found or skipped because of board size limits/d' >&2
  fi
}

fsx_uci_persistent_timeout_cleanup() {
  if [[ "${FSX_UCI_WORKER_LOCK_HELD:-0}" == 1 ]]; then
    fsx_uci_worker_stop "${FSX_UCI_WORKER_LOCK_DIR:-${FSX_UCI_WORKER_DIR:-}}"
    FSX_UCI_WORKER_LOCK_HELD=0
  fi
  exit 124
}

fsx_uci_run_persistent_inner() {
  local engine="$1"
  local variant_path="$2"
  local variant="$3"
  local cmds="$4"
  local wdir="${FSX_UCI_WORKER_DIR}"
  local desired_key timeout_secs
  desired_key="${engine}|$(fsx_uci_file_stamp "$engine")|${variant_path}|$(fsx_uci_file_digest "$variant_path")"
  timeout_secs=$(fsx_uci_timeout_seconds)

  FSX_UCI_WORKER_LOCK_DIR="$wdir"
  FSX_UCI_WORKER_LOCK_HELD=0
  exec 9>"${wdir}/worker.lock"
  trap fsx_uci_persistent_timeout_cleanup TERM INT
  flock 9
  FSX_UCI_WORKER_LOCK_HELD=1

  local alive=0 cur_pid="" cur_key=""
  if [[ -f "${wdir}/pid" && -f "${wdir}/key" && -p "${wdir}/in.fifo" && -p "${wdir}/out.fifo" ]]; then
    cur_pid=$(<"${wdir}/pid")
    cur_key=$(<"${wdir}/key")
    if [[ "$cur_key" == "$desired_key" && "$cur_pid" =~ ^[0-9]+$ ]] && kill -0 "$cur_pid" 2>/dev/null; then
      alive=1
    fi
  fi

  if (( ! alive )); then
    fsx_uci_worker_stop "$wdir"
    mkfifo "${wdir}/in.fifo" "${wdir}/out.fifo"
    : > "${wdir}/err.file"
    (
      exec 3<>"${wdir}/in.fifo" 4<>"${wdir}/out.fifo"
      exec "$engine" <&3 >&4 3>&- 4>&- 9>&- 2>"${wdir}/err.file"
    ) </dev/null >/dev/null 2>&1 &
    cur_pid=$!
    printf '%s\n' "$cur_pid" > "${wdir}/pid"
    printf '%s\n' "$desired_key" > "${wdir}/key"

    printf 'uci\nsetoption name VariantPath value %s\nisready\n' "$variant_path" > "${wdir}/in.fifo"
    local init_line init_ok=0
    while IFS= read -t "$timeout_secs" -r init_line; do
      if [[ "$init_line" == "readyok" ]]; then
        init_ok=1
        break
      fi
    done < "${wdir}/out.fifo"
    if (( ! init_ok )); then
      fsx_uci_worker_stop "$wdir"
      FSX_UCI_WORKER_LOCK_HELD=0
      exit 124
    fi
  fi

  local err_before=0 err_after=0 needs_perft=0
  err_before=$(wc -c < "${wdir}/err.file")
  if LC_ALL=C grep -Eq '^[[:space:]]*go[[:space:]]+perft[[:space:]]+[0-9]+[[:space:]]*$' <<< "$cmds"; then
    needs_perft=1
  fi

  # The appended isready plus any isready lines inside cmds each produce
  # a readyok; consume all of them so leftover output cannot desync the
  # next query on this worker. Count under LC_ALL=C so the whitespace
  # trim matches the engine tokenizer (ASCII isspace): in UTF-8 locales
  # bash [[:space:]] also trims e.g. U+2003, which the engine does not
  # treat as whitespace, and counting such a line would wait forever
  # for a readyok that never comes.
  local expected_ready
  expected_ready=$(
    export LC_ALL=C
    ready_n=1
    while IFS= read -r ready_line || [[ -n "$ready_line" ]]; do
      ready_line="${ready_line#"${ready_line%%[![:space:]]*}"}"
      ready_line="${ready_line%"${ready_line##*[![:space:]]}"}"
      if [[ "$ready_line" == "isready" ]]; then
        ready_n=$((ready_n + 1))
      fi
    done <<< "$cmds"
    printf '%s' "$ready_n"
  )

  printf 'setoption name UCI_Variant value %s\n%s\nisready\n' "$variant" "$cmds" > "${wdir}/in.fifo"

  local line ready_count=0 got_perft=0
  while IFS= read -t "$timeout_secs" -r line; do
    if [[ "$line" == "readyok" ]]; then
      ready_count=$((ready_count + 1))
      if (( ready_count >= expected_ready && (!needs_perft || got_perft) )); then
        break
      fi
      continue
    fi
    printf '%s\n' "$line"
    if (( needs_perft )) && [[ "$line" == "Nodes searched: "* ]]; then
      got_perft=1
      if (( ready_count >= expected_ready )); then
        break
      fi
    fi
  done < "${wdir}/out.fifo"

  err_after=$(wc -c < "${wdir}/err.file")
  if (( err_after > err_before )); then
    tail -c "+$((err_before + 1))" "${wdir}/err.file" | fsx_uci_filter_stderr
  fi

  if (( ready_count < expected_ready || (needs_perft && ! got_perft) )); then
    fsx_uci_worker_stop "$wdir"
    FSX_UCI_WORKER_LOCK_HELD=0
    exit 124
  fi
}

fsx_uci_run_persistent() {
  local engine="$1"
  local variant_path="$2"
  local variant="$3"
  local cmds="$4"
  local rc=0

  # Bound lock acquisition, FIFO opens/writes, and response reads as one
  # transaction. Cleanup happens inside fsx_uci_run_persistent_inner while
  # it owns the worker lock; timing out while waiting for the lock must
  # leave the active worker untouched.
  timeout "${UCI_TIMEOUT:-60s}" bash -c '
    source "$1"
    shift
    fsx_uci_run_persistent_inner "$@"
  ' _ "${UCI_LIB_DIR}/uci.sh" "$engine" "$variant_path" "$variant" "$cmds" || rc=$?
  return "$rc"
}

run_uci() {
  local engine="$1"
  local variant_path="$2"
  local variant="$3"
  shift 3

  if [[ "${FSX_UCI_PERSISTENT:-1}" == 1 \
      && -n "${FSX_UCI_WORKER_DIR:-}" && -d "${FSX_UCI_WORKER_DIR}" \
      && "${FSX_SHOW_VARIANT_LOAD_SUMMARIES:-0}" != 1 \
      && -n "$variant" && -f "$variant_path" ]] \
      && command -v flock >/dev/null 2>&1; then
    local cmds
    cmds=$(cat)
    if fsx_uci_cmds_are_stateless "$cmds"; then
      fsx_uci_run_persistent "$engine" "$variant_path" "$variant" "$cmds"
      return $?
    fi
    {
      printf 'uci\n'
      printf 'setoption name VariantPath value %s\n' "$variant_path"
      printf 'setoption name UCI_Variant value %s\n' "$variant"
      printf '%s\n' "$cmds"
      printf 'quit\n'
    } | if [[ "${FSX_SHOW_VARIANT_LOAD_SUMMARIES:-0}" == 1 \
            || "${FSX_QUIET_VARIANT_LOAD_SUMMARIES:-0}" != 1 ]]; then
      uci_timeout "$engine"
    else
      uci_timeout "$engine" 2> >(sed \
        -e '/^\[[0-9][0-9]*\] variants skipped because of board size limits/d' \
        -e '/^\[[0-9][0-9]*\] variant templates not found or skipped because of board size limits/d' >&2)
    fi
    return $?
  fi

  {
    printf 'uci\n'
    printf 'setoption name VariantPath value %s\n' "$variant_path"
    printf 'setoption name UCI_Variant value %s\n' "$variant"
    cat
    printf 'quit\n'
  } | if [[ "${FSX_SHOW_VARIANT_LOAD_SUMMARIES:-0}" == 1 \
          || "${FSX_QUIET_VARIANT_LOAD_SUMMARIES:-0}" != 1 ]]; then
    uci_timeout "$engine"
  else
    uci_timeout "$engine" 2> >(sed \
      -e '/^\[[0-9][0-9]*\] variants skipped because of board size limits/d' \
      -e '/^\[[0-9][0-9]*\] variant templates not found or skipped because of board size limits/d' >&2)
  fi
}

run_uci_cmds() {
  local engine="$1"
  local variant_path="$2"
  local variant="$3"
  local cmds="$4"
  run_uci "$engine" "$variant_path" "$variant" <<< "$cmds"
}

run_cmds() {
  run_uci_cmds "$@"
}

declare -A FSX_VARIANT_CATALOG_LOADED=()
declare -A FSX_VARIANT_CATALOG_OUTPUT=()
declare -A FSX_VARIANT_CATALOG_NAMES=()

fsx_variant_catalog_cache_key() {
  local engine="$1"
  local variant_path="$2"
  local variant_digest="${3:-$(fsx_uci_file_digest "$variant_path")}"
  printf '%s\x1f%s\x1f%s\x1f%s' \
    "${engine}" "$(fsx_uci_file_stamp "$engine")" "${variant_path}" "${variant_digest}"
}

fsx_variant_catalog_ensure() {
  local engine="$1"
  local variant_path="${2:-${VARIANTS}}"
  local variant_digest="$(fsx_uci_file_digest "$variant_path")"
  local cache_key
  cache_key=$(fsx_variant_catalog_cache_key "$engine" "$variant_path" "$variant_digest")

  if [[ -z "${FSX_VARIANT_CATALOG_LOADED["$cache_key"]:-}" ]]; then
    local disk_file="" cat_out="" probe_status=0 catalog_ok=0
    if [[ -n "${FSX_UCI_CACHE_DIR:-}" && -d "${FSX_UCI_CACHE_DIR}" && -f "$variant_path" ]]; then
      local stamp
      stamp=$(printf '%s|%s|%s|%s' "$engine" "$(fsx_uci_file_stamp "$engine")" \
        "$variant_path" "$variant_digest" | cksum | awk '{print $1 "-" $2}')
      disk_file="${FSX_UCI_CACHE_DIR}/catalog-${stamp}.txt"
    fi

    # Only a complete probe may be cached, in memory or on disk. The
    # probe sends uci twice (before and after setoption VariantPath);
    # only the second response reflects the configured catalog, so a
    # complete probe shows at least two uciok lines and exits 0. A
    # timed-out or partial probe must not poison the shared cache for
    # later suites; retry once here, and the next ensure retries again.
    if [[ -n "$disk_file" && -f "$disk_file" ]]; then
      cat_out=$(<"$disk_file")
      if (( $(grep -c '^uciok$' <<<"$cat_out") >= 2 )); then
        catalog_ok=1
      fi
    fi
    local probe_attempt=0
    while (( ! catalog_ok && probe_attempt < 2 )); do
      probe_attempt=$((probe_attempt + 1))
      probe_status=0
      cat_out=$( {
        printf 'uci\n'
        printf 'setoption name VariantPath value %s\n' "$variant_path"
        printf 'uci\n'
        printf 'quit\n'
      } | uci_timeout "$engine" 2>&1 ) || probe_status=$?
      if (( probe_status == 0 )) && (( $(grep -c '^uciok$' <<<"$cat_out") >= 2 )); then
        catalog_ok=1
        if [[ -n "$disk_file" ]]; then
          local tmp_file="${disk_file}.tmp.$$"
          printf '%s' "$cat_out" > "$tmp_file" && mv -f "$tmp_file" "$disk_file" || rm -f "$tmp_file"
        fi
      fi
    done

    FSX_VARIANT_CATALOG_OUTPUT["$cache_key"]="$cat_out"
    FSX_VARIANT_CATALOG_NAMES["$cache_key"]=" $(awk '
      $1 == "option" {
        for (i = 1; i < NF; ++i)
          if ($i == "var")
            printf "%s ", $(i + 1)
      }
    ' <<<"$cat_out")"
    if (( catalog_ok )); then
      FSX_VARIANT_CATALOG_LOADED["$cache_key"]=1
    else
      echo "warning: variant catalog probe failed for ${engine} (${variant_path}); result will not be cached" >&2
    fi
  fi
}

fsx_variant_catalog() {
  local engine="$1"
  local variant_path="${2:-${VARIANTS}}"
  local variant_digest="$(fsx_uci_file_digest "$variant_path")"
  local cache_key
  cache_key=$(fsx_variant_catalog_cache_key "$engine" "$variant_path" "$variant_digest")

  fsx_variant_catalog_ensure "$engine" "$variant_path"
  printf '%s' "${FSX_VARIANT_CATALOG_OUTPUT["$cache_key"]}"
}

# True when the engine's UCI_Variant combo lists the variant. Backs probes
# for variants that print no selection banner (standard variants).
fsx_variant_listed_in_catalog() {
  local engine="$1"
  local variant="$2"
  local variant_path="${3:-${VARIANTS}}"
  local variant_digest="$(fsx_uci_file_digest "$variant_path")"
  local cache_key
  cache_key=$(fsx_variant_catalog_cache_key "$engine" "$variant_path" "$variant_digest")

  fsx_variant_catalog_ensure "$engine" "$variant_path"
  [[ "${FSX_VARIANT_CATALOG_NAMES["$cache_key"]}" == *" ${variant} "* ]]
}

probe_variant_available() {
  local engine="$1"
  local variant="$2"
  local variant_path="${3:-${VARIANTS}}"
  local variant_digest="$(fsx_uci_file_digest "$variant_path")"
  local out status=1 cache_key
  cache_key=$(fsx_variant_catalog_cache_key "$engine" "$variant_path" "$variant_digest")

  fsx_variant_load_metadata "$variant_path" "$variant_digest"
  local metadata_key="${variant_path}::${variant}"
  if [[ -n "${FSX_VARIANT_PARENT["$metadata_key"]+declared}" ]]; then
    fsx_variant_catalog_ensure "$engine" "$variant_path"
    out="${FSX_VARIANT_CATALOG_OUTPUT["$cache_key"]}"
    if [[ "${FSX_VARIANT_CATALOG_NAMES["$cache_key"]}" == *" ${variant} "* ]]; then
      status=0
    fi
  else
    out=$(FSX_SHOW_VARIANT_LOAD_SUMMARIES=1 run_uci "$engine" "$variant_path" "$variant" <<<'d' 2>&1)
    if grep -Fq "info string variant ${variant} " <<<"$out"; then
      status=0
    elif fsx_variant_listed_in_catalog "$engine" "$variant" "$variant_path"; then
      # Standard variants intentionally print no info line on selection;
      # catalog membership proves the engine registered the variant.
      status=0
    fi
  fi
  FSX_VARIANT_PROBE_OUTPUT="$out"
  export FSX_VARIANT_PROBE_OUTPUT
  return "$status"
}

declare -A FSX_VARIANT_META_LOADED=()
declare -A FSX_VARIANT_PARENT=()
declare -A FSX_VARIANT_MAX_FILE=()
declare -A FSX_VARIANT_MAX_RANK=()

fsx_file_index() {
  local value="${1,,}"
  if [[ "$value" =~ ^[0-9]+$ ]]; then
    echo $((10#$value - 1))
  else
    local code
    printf -v code '%d' "'${value:0:1}"
    echo $((code - 97))
  fi
}

fsx_variant_load_metadata() {
  local variant_path="$1"
  local kind v val key digest
  digest="${2:-$(fsx_uci_file_digest "$variant_path")}" || return 1

  if [[ "${FSX_VARIANT_META_LOADED["$variant_path"]:-}" == "$digest" ]]; then
    return
  fi
  # Removed sections and dimensions must disappear on a rewrite too.
  if [[ -n "${FSX_VARIANT_META_LOADED["$variant_path"]:-}" ]]; then
    for key in "${!FSX_VARIANT_PARENT[@]}"; do
      if [[ "$key" == "${variant_path}::"* ]]; then
        unset 'FSX_VARIANT_PARENT[$key]' 'FSX_VARIANT_MAX_FILE[$key]' 'FSX_VARIANT_MAX_RANK[$key]'
      fi
    done
  fi

  while IFS=$'\t' read -r kind v val; do
    case "$kind" in
      P) FSX_VARIANT_PARENT["${variant_path}::${v}"]="$val" ;;
      F) FSX_VARIANT_MAX_FILE["${variant_path}::${v}"]="$val" ;;
      R) FSX_VARIANT_MAX_RANK["${variant_path}::${v}"]="$val" ;;
    esac
  done < <(awk '
    /^\[.*\]$/ {
      sec = substr($0, 2, length($0) - 2)
      colon = index(sec, ":")
      if (colon > 0) {
        cur = substr(sec, 1, colon - 1)
        par = substr(sec, colon + 1)
        if (par == cur) par = ""
      } else {
        cur = sec
        par = ""
      }
      printf "P\t%s\t%s\n", cur, par
      next
    }
    cur != "" && /^maxFile = / {
      val = substr($0, 11)
      if (val ~ /^[0-9]+$/) {
        idx = int(val) - 1
      } else {
        idx = index("abcdefghijklmnopqrstuvwxyz", tolower(substr(val, 1, 1))) - 1
      }
      printf "F\t%s\t%d\n", cur, idx
      next
    }
    cur != "" && /^maxRank = / {
      val = substr($0, 11)
      printf "R\t%s\t%d\n", cur, int(val) - 1
      next
    }
  ' "$variant_path")

  FSX_VARIANT_META_LOADED["$variant_path"]="$digest"
}

# Largest board limits over a variant and all its ancestors. A variant can
# only load when its whole inheritance chain (including templates) fits
# the build, so scope decisions must use the ancestral maximum rather
# than the nearest-defined limits.
fsx_variant_ancestral_limits() {
  local variant_path="$1"
  local variant="$2"
  local current="$variant"
  local key parent
  local max_file=-1
  local max_rank=-1
  local depth=0

  fsx_variant_load_metadata "$variant_path"

  while [[ -n "$current" && $depth -lt 32 ]]; do
    key="${variant_path}::${current}"
    if [[ -n "${FSX_VARIANT_MAX_FILE["$key"]:-}" ]]; then
      [[ "${FSX_VARIANT_MAX_FILE["$key"]}" -gt $max_file ]] && max_file="${FSX_VARIANT_MAX_FILE["$key"]}"
    fi
    if [[ -n "${FSX_VARIANT_MAX_RANK["$key"]:-}" ]]; then
      [[ "${FSX_VARIANT_MAX_RANK["$key"]}" -gt $max_rank ]] && max_rank="${FSX_VARIANT_MAX_RANK["$key"]}"
    fi
    parent="${FSX_VARIANT_PARENT["$key"]:-}"
    if [[ -z "$parent" || "$parent" == "$current" ]]; then
      break
    fi
    current="$parent"
    ((++depth))
  done

  [[ $max_file -lt 0 ]] && max_file=7
  [[ $max_rank -lt 0 ]] && max_rank=7
  printf '%s %s\n' "$max_file" "$max_rank"
}

fsx_variant_effective_limits() {
  local variant_path="$1"
  local variant="$2"
  local current="$variant"
  local key parent
  local max_file=-1
  local max_rank=-1
  local depth=0

  fsx_variant_load_metadata "$variant_path"

  while [[ -n "$current" && $depth -lt 32 ]]; do
    key="${variant_path}::${current}"
    if [[ $max_file -lt 0 && -n "${FSX_VARIANT_MAX_FILE["$key"]:-}" ]]; then
      max_file="${FSX_VARIANT_MAX_FILE["$key"]}"
    fi
    if [[ $max_rank -lt 0 && -n "${FSX_VARIANT_MAX_RANK["$key"]:-}" ]]; then
      max_rank="${FSX_VARIANT_MAX_RANK["$key"]}"
    fi
    parent="${FSX_VARIANT_PARENT["$key"]:-}"
    if [[ -z "$parent" || "$parent" == "$current" ]]; then
      break
    fi
    current="$parent"
    ((++depth))
  done

  [[ $max_file -lt 0 ]] && max_file=7
  [[ $max_rank -lt 0 ]] && max_rank=7
  printf '%s %s\n' "$max_file" "$max_rank"
}

fsx_build_variant_limits() {
  fsx_board_limits "$(fsx_engine_family "$ROOT_DIR" "$1")"
}

# Expected suite board as "<maxFileIdx> <maxRankIdx>". run.sh exports
# FSX_EXPECTED_BOARD per suite from its board family; standalone runs
# default to the actual engine's limits.
fsx_expected_board_limits() {
  if [[ -n "${FSX_EXPECTED_BOARD:-}" ]]; then
    printf '%s\n' "${FSX_EXPECTED_BOARD}"
  else
    fsx_build_variant_limits "${1:-}"
  fi
}

# Classify variant availability for an engine without side effects.
# Prints one of: available, in-scope-missing, out-of-scope, missing.
# - available: the engine loads the variant.
# - in-scope-missing: board-size absence, but the variant fits the expected
#   suite board, so running here would silently drop promised coverage.
# - out-of-scope: board-size absence for a variant outside the expected
#   suite board (or blocked by a template that the expected board cannot
#   provide either); skipping is legitimate.
# - missing: absent for non-size reasons; always a regression.
fsx_variant_board_status_into() {
  local out_var="$1"
  local engine="$2"
  local variant="$3"
  local variant_path="${4:-${VARIANTS}}"
  local variant_file variant_rank build_file build_rank expected_file expected_rank

  if probe_variant_available "$engine" "$variant" "$variant_path"; then
    printf -v "$out_var" '%s' "available"
    return 0
  fi

  # Scope the absence against the ancestral maximum: children of skipped
  # templates (e.g. hex-7x7 of hex) cannot load even when their own
  # limits look small.
  read -r variant_file variant_rank < <(fsx_variant_ancestral_limits "$variant_path" "$variant")
  read -r build_file build_rank < <(fsx_build_variant_limits "$engine")
  if [[ $variant_file -gt $build_file || $variant_rank -gt $build_rank ]] \
      || fsx_variant_skipped_by_build_output "$variant" "$variant_path"; then
    read -r expected_file expected_rank < <(fsx_expected_board_limits "$engine")
    if [[ $variant_file -le $expected_file && $variant_rank -le $expected_rank ]] \
        && ! fsx_variant_template_blocked_same_board "$variant" "$variant_path" "$build_file" "$build_rank" "$expected_file" "$expected_rank"; then
      printf -v "$out_var" '%s' "in-scope-missing"
    else
      printf -v "$out_var" '%s' "out-of-scope"
    fi
    return 0
  fi

  printf -v "$out_var" '%s' "missing"
}

fsx_variant_board_status() {
  local _status
  fsx_variant_board_status_into _status "$@"
  echo "$_status"
}

# True when the variant is blocked by a size-skipped template that the
# expected board cannot provide either (i.e. the actual and expected
# boards agree, so a larger suite engine would skip it just the same).
# Such variants are out of scope rather than dropped coverage.
fsx_variant_template_blocked_same_board() {
  local variant="$1"
  local variant_path="$2"
  local build_file="$3"
  local build_rank="$4"
  local expected_file="$5"
  local expected_rank="$6"
  local out="${FSX_VARIANT_PROBE_OUTPUT:-}"

  [[ $build_file -eq $expected_file && $build_rank -eq $expected_rank ]] || return 1
  [[ -n "$out" ]] || return 1
  fsx_variant_skipped_by_build_output "$variant" "$variant_path" "$out" || return 1

  # Only template-driven blocks qualify: the plain variants-skipped line
  # carries no names, so a match implies a template (ancestor) was listed.
  local summary_line
  summary_line=$(grep -E 'variant templates not found or skipped because of board size limits' <<<"$out" || true)
  [[ -n "$summary_line" ]] || return 1
  [[ "${summary_line}" == *"("* ]] || return 1

  local current key parent depth=0
  local names name
  local -a parsed_names
  current="$variant"
  fsx_variant_load_metadata "$variant_path"
  while [[ -n "$current" && $depth -lt 32 ]]; do
    key="${variant_path}::${current}"
    parent="${FSX_VARIANT_PARENT["$key"]:-}"
    if [[ -z "$parent" || "$parent" == "$current" ]]; then
      break
    fi
    names="${summary_line#*\(}"
    names="${names%%\)*}"
    IFS=',' read -r -a parsed_names <<<"${names}"
    for name in "${parsed_names[@]}"; do
      name="${name#"${name%%[![:space:]]*}"}"
      name="${name%"${name##*[![:space:]]}"}"
      [[ "${name}" == "${parent}" ]] && return 0
    done
    current="$parent"
    ((++depth))
  done

  return 1
}

# Enforce a board status: 0 when usable, 1 for a legitimate skip, loud
# exit 1 when coverage would be silently dropped. FSX_ALLOW_SMALL_BOARD=1
# downgrades loud failures to skips for intentional small-board runs.
fsx_enforce_board_status() {
  local status="$1"
  local engine="$2"
  local variant="$3"
  local variant_path="${4:-${VARIANTS:-}}"
  case "$status" in
    available)
      return 0
      ;;
    out-of-scope)
      echo "SKIP-BOARDSIZE: ${variant} is outside the expected suite board; skipping on ${engine##*/}" >&2
      fsx_test_note_skip "${variant} is outside the expected suite board ${FSX_EXPECTED_BOARD:-}; skipped on ${engine##*/}"
      return 1
      ;;
    in-scope-missing)
      if [[ "${FSX_ALLOW_SMALL_BOARD:-0}" == 1 ]]; then
        echo "SKIP-BOARDSIZE: ${variant} exceeds ${engine##*/} limits; skip allowed by FSX_ALLOW_SMALL_BOARD=1" >&2
        fsx_test_note_skip "${variant} exceeds ${engine##*/} limits; allowed by FSX_ALLOW_SMALL_BOARD=1"
        return 1
      fi
      echo "expected variant '${variant}' fits the suite board but ${engine##*/} cannot load it; refusing to silently drop coverage" >&2
      echo "run with a larger-board engine or set FSX_ALLOW_SMALL_BOARD=1 to allow the skip" >&2
      exit 1
      ;;
    *)
      if [[ "${FSX_TEST_PROFILE:-strict}" == portable ]]; then
        fsx_test_note_skip "${variant} is unavailable in portable profile on ${engine##*/}"
        return 1
      fi
      echo "expected variant '${variant}' is missing from ${variant_path}" >&2
      echo "build target ${engine##*/} should provide it; treat this as a regression" >&2
      exit 1
      ;;
  esac
}

fsx_variant_exceeds_build_limits() {
  local engine="$1"
  local variant="$2"
  local variant_path="${3:-${VARIANTS}}"
  local variant_file variant_rank build_file build_rank

  read -r variant_file variant_rank < <(fsx_variant_effective_limits "$variant_path" "$variant")
  read -r build_file build_rank < <(fsx_build_variant_limits "$engine")

  [[ $variant_file -gt $build_file || $variant_rank -gt $build_rank ]]
}

fsx_variant_skipped_by_build_output() {
  local variant="$1"
  local variant_path="${2:-${VARIANTS}}"
  local out="${3:-${FSX_VARIANT_PROBE_OUTPUT:-}}"
  local summary_lines candidate
  local -a candidates

  if [[ -z "$out" ]]; then
    return 1
  fi

  summary_lines=$(grep -E 'variants skipped because of board size limits|variant templates not found or skipped because of board size limits' <<<"$out" || true)
  if [[ -z "$summary_lines" ]]; then
    return 1
  fi

  candidates=("$variant")
  fsx_variant_load_metadata "$variant_path"
  local current="$variant" key parent depth=0
  while [[ -n "$current" && $depth -lt 32 ]]; do
    key="${variant_path}::${current}"
    parent="${FSX_VARIANT_PARENT["$key"]:-}"
    if [[ -z "$parent" || "$parent" == "$current" ]]; then
      break
    fi
    candidates+=("$parent")
    current="$parent"
    ((++depth))
  done

  local candidate_name summary_line names name
  local -a parsed_names
  for candidate_name in "${candidates[@]}"; do
    while IFS= read -r summary_line; do
      [[ "${summary_line}" == *"("* ]] || continue
      names="${summary_line#*\(}"
      names="${names%%\)*}"
      IFS=',' read -r -a parsed_names <<<"${names}"
      for name in "${parsed_names[@]}"; do
        name="${name#"${name%%[![:space:]]*}"}"
        name="${name%"${name##*[![:space:]]}"}"
        [[ "${name}" == "${candidate_name}" ]] && return 0
      done
    done <<<"${summary_lines}"
  done

  return 1
}

variant_available() {
  local engine="$1"
  local variant="$2"
  local variant_path="${3:-${VARIANTS}}"
  local _status

  fsx_variant_board_status_into _status "$engine" "$variant" "$variant_path"
  fsx_enforce_board_status "$_status" "$engine" "$variant" "$variant_path"
}

cleanup_tmp_ini() {
  if [[ -n "${FSX_TMP_INI:-}" && -e "${FSX_TMP_INI}" ]]; then
    rm -f "${FSX_TMP_INI}"
  fi
  FSX_TMP_INI=
  TMP_VARIANTS=
}

create_tmp_ini() {
  cleanup_tmp_ini
  FSX_TMP_INI=$(mktemp "${TMPDIR:-/tmp}/fsx-uci-XXXXXX.ini")
  export FSX_TMP_INI
  TMP_VARIANTS="${FSX_TMP_INI}"
  export TMP_VARIANTS
}

init_tmp_ini() {
  create_tmp_ini
  fsx_add_exit_cleanup cleanup_tmp_ini
}

load_inline_variants() {
  create_tmp_ini
  cat >"${FSX_TMP_INI}"
  fsx_add_exit_cleanup cleanup_tmp_ini
}

uci_position_command() {
  local fen_or_startpos="$1"
  shift

  if [[ "$fen_or_startpos" == "startpos" ]]; then
    printf 'position startpos'
  else
    printf 'position fen %s' "$fen_or_startpos"
  fi

  if (($#)); then
    printf ' moves %s' "$*"
  fi
  printf '\n'
}

run_perft() {
  local variant="$1"
  local fen_or_startpos="$2"
  local depth="$3"

  run_uci "${ENGINE}" "${VARIANTS}" "${variant}" <<UCI
$(uci_position_command "${fen_or_startpos}")
go perft ${depth}
UCI
}

run_display() {
  local variant="$1"
  local fen_or_startpos="$2"
  shift 2

  run_uci "${ENGINE}" "${VARIANTS}" "${variant}" <<UCI
$(uci_position_command "${fen_or_startpos}" "$@")
d
UCI
}

engine_config_output() {
  if [[ -z "${FSX_ENGINE_CONFIG_OUTPUT:-}" ]]; then
    FSX_ENGINE_CONFIG_OUTPUT=$(make -C "${ROOT_DIR}/src" -s config-sanity)
    export FSX_ENGINE_CONFIG_OUTPUT
  fi
  printf '%s\n' "${FSX_ENGINE_CONFIG_OUTPUT}"
}

engine_config_value() {
  local key="$1"
  engine_config_output | sed -n "s/^${key}: //p" | tail -n1
}

run_engine_stdin() {
  local engine="$1"
  local input="$2"

  printf '%s' "$input" | uci_timeout "$engine" 2>&1
}

bench_nodes() {
  awk '/Nodes searched  : / {print $4}' | tail -n1
}

expect_engine_setup() {
  local spawn_args="${1:-}"

  printf '   set engine [lindex $argv 0]\n'
  printf '   spawn $engine%s\n' "${spawn_args:+ ${spawn_args}}"
  # Fail any later expect on timeout instead of passing vacuously. This must
  # come after spawn: expect_after binds to the current spawn id, and
  # defining it earlier breaks matching entirely.
  printf '   expect_after { timeout { exit 1 } }\n'
}

run_expect() {
  local timeout_seconds="${EXPECT_TIMEOUT:-20}"
  local exp_file output_file status
  local harness_header harness_trailer

  exp_file=$(mktemp "${TMPDIR:-/tmp}/fsx-expect-XXXXXX.exp")
  output_file=$(mktemp "${TMPDIR:-/tmp}/fsx-expect-XXXXXX.out")
  cat >"${exp_file}"

  # Harden every expect script: a bare `expect pattern` returns normally on
  # timeout or premature EOF, which would pass assertions vacuously. Align
  # Tcl's per-expect timeout with the outer timeout, and refuse a non-zero
  # engine exit at the end. (Timeout failures themselves are enforced by the
  # expect_after guard that expect_engine_setup emits after spawn.)
  harness_header=$(printf 'set timeout %s\n' "${timeout_seconds}")
  harness_trailer=$(printf '\nset fsx_wait_status [wait]\nif {[lindex $fsx_wait_status 3] != 0} { exit 1 }\n')
  {
    printf '%s\n' "${harness_header}"
    cat "${exp_file}"
    printf '%s\n' "${harness_trailer}"
  } >"${exp_file}.wrapped"
  mv -f "${exp_file}.wrapped" "${exp_file}"

  if timeout "${timeout_seconds}" expect "${exp_file}" "$@" >"${output_file}" 2>&1; then
    status=0
  else
    status=$?
    cat "${output_file}" >&2
  fi

  if (( status == 0 )); then
    cat "${output_file}"
  fi
  rm -f "${exp_file}" "${output_file}"
  return "${status}"
}


assert_contains() {
  local haystack="$1"
  local pattern="$2"
  local context="${3:-contains}"

  if ! grep -Eq "$pattern" <<<"$haystack"; then
    echo "expected output to ${context}: $pattern" >&2
    echo "actual output:" >&2
    printf '%s\n' "$haystack" >&2
    return 1
  fi
}

assert_not_contains() {
  local haystack="$1"
  local pattern="$2"
  local context="${3:-not contain}"

  if grep -Eq "$pattern" <<<"$haystack"; then
    echo "expected output to ${context}: $pattern" >&2
    echo "actual output:" >&2
    printf '%s\n' "$haystack" >&2
    return 1
  fi
}

assert_nodes() {
  local haystack="$1"
  local expected="$2"

  assert_contains "$haystack" "^Nodes searched: ${expected}$" "have exact node count"
}
