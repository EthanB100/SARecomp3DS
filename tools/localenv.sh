# tools/localenv.sh - sourced by the shell tools: loads tools/local.env (or $SA_LOCAL_ENV).
#
#   . "$(dirname "$0")/localenv.sh"
#
# local.env holds KEY=VALUE lines (see local.env.example). A key already set in the environment wins over the file.
# Values use forward slashes (C:/dir/file works in Git Bash, PowerShell and Python alike). Then two functions:
# sa_require (stop when a setting is missing) and sa_content (the snapshot folder). tools/localenv.py is the Python
# side, tools/localenv.ps1 the PowerShell side.
_sa_cr=$(printf '\r')
# this file's folder: bash knows it; a POSIX sh (dash) does not parse ${BASH_SOURCE[0]}, so it is behind eval and the
# caller's $0 stands in (the callers are in tools/; from elsewhere the git fallback below still finds the file)
if [ -n "${BASH_VERSION:-}" ]; then eval '_sa_src=${BASH_SOURCE[0]:-$0}'; else _sa_src=$0; fi
_sa_dir="$(dirname "$_sa_src")"
_sa_tools=$(cd "$_sa_dir" 2>/dev/null && pwd) # kept for sa_content (the snapshot setup.sh made in build/snapshot)
_sa_env="${SA_LOCAL_ENV:-$_sa_dir/local.env}"
if [ ! -f "$_sa_env" ] && [ -z "${SA_LOCAL_ENV:-}" ]; then
  # a git worktree has no ignored files: use the main checkout's tools/local.env
  _sa_common=$(git -C "$_sa_dir" rev-parse --path-format=absolute --git-common-dir 2>/dev/null) &&
    [ -f "$_sa_common/../tools/local.env" ] && _sa_env="$_sa_common/../tools/local.env"
fi
if [ -f "$_sa_env" ]; then
  while IFS= read -r _sa_line || [ -n "$_sa_line" ]; do
    _sa_line=${_sa_line%"$_sa_cr"}
    case "$_sa_line" in ''|'#'*) continue ;; esac
    _sa_k=${_sa_line%%=*}; _sa_v=${_sa_line#*=}
    case "$_sa_v" in \"*\") _sa_v=${_sa_v#\"}; _sa_v=${_sa_v%\"} ;; esac
    # a key is a variable name (letters, digits, _; not a digit first): anything else is skipped, so a line of the
    # file never becomes shell code in the eval below
    case "$_sa_k" in ''|[0-9]*|*[!A-Za-z0-9_]*) continue ;; esac
    [ -n "$_sa_v" ] || continue
    eval "[ -n \"\${$_sa_k+x}\" ]" || export "$_sa_k=$_sa_v"
  done < "$_sa_env"
fi
unset _sa_cr _sa_src _sa_dir _sa_common _sa_env _sa_line _sa_k _sa_v
# sa_require KEY "what it is": stop with a clear message when a setting is missing
sa_require() {
  eval "_v=\${$1:-}"
  if [ -z "$_v" ]; then
    echo "error: $1 ($2) is not set. Copy tools/local.env.example to tools/local.env and fill it in, or set $1 in the environment." >&2
    exit 2
  fi
}
# sa_content: sets CONTENT to the folder with the RAM snapshot (postpal-main-ram.bin): CONTENT if set, else SA_CONTENT
# (environment or local.env), else the newest content-* folder that the PC installer wrote under
# %LOCALAPPDATA%/SARecomp/experimental-content, else the checkout's build/snapshot when tools/setup.sh made the snapshot
# there from the disc; the folder found is named on a printed line (stderr) so the choice is never silent.
# CONTENT stays empty when there is none: the caller says what is missing.
sa_content() {
  CONTENT=${CONTENT:-${SA_CONTENT:-}}
  [ -z "$CONTENT" ] || return 0
  _sa_la=$(cygpath -u "${LOCALAPPDATA:-$USERPROFILE/AppData/Local}" 2>/dev/null) || _sa_la=
  if [ -n "$_sa_la" ]; then
    CONTENT=$(ls -d "$_sa_la"/SARecomp/experimental-content/content-* 2>/dev/null | tail -1)
    [ -z "$CONTENT" ] || echo "content: $CONTENT (found in the PC installer's folder; set SA_CONTENT to choose)" >&2
  fi
  if [ -z "$CONTENT" ] && [ -n "${_sa_tools:-}" ] && [ -f "$_sa_tools/../build/snapshot/postpal-main-ram.bin" ]; then
    CONTENT=$(cd "$_sa_tools/../build/snapshot" && pwd)
    echo "content: $CONTENT (made from your disc by tools/setup.sh; set SA_CONTENT to choose)" >&2
  fi
  unset _sa_la
}
