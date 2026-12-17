#!/bin/sh
# Claude Code PostToolUse hook: formats a C file of src/ or test/ after an
# edit, with the clang-format major version CI uses (see CLAUDE.md). Reads
# the hook input (JSON) on stdin; never blocks the edit.
want=23
file=$(python3 -c 'import json,sys; print(json.load(sys.stdin).get("tool_input",{}).get("file_path",""))' 2>/dev/null)
case "$file" in
  */src/*.c|*/src/*.h|*/test/*.c|*/test/*.h) ;;
  *) exit 0 ;;
esac
have=$(clang-format --version 2>/dev/null | sed -n 's/.*version \([0-9]*\).*/\1/p')
if [ "$have" != "$want" ]; then
  echo "clang-format $want not found (have: ${have:-none}); $file not formatted: pip install 'clang-format==$want.1.*'" >&2
  exit 0
fi
clang-format -i "$file"
exit 0
