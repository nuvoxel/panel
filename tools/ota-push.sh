#!/usr/bin/env bash
# Build FillaPanel and push it to a panel over the network.
#
#   tools/ota-push.sh <panel-host> [--no-build]
#   tools/ota-push.sh <panel-host> --reboot          (restart only)
#
# Token: $FILLA_PANEL_TOKEN or ~/.config/fillapanel/token (see tools/panelctl.py).
# The panel refuses unless its machine is idle and no app is moving a file through it.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; proj="$here/.."
host="${1:?usage: ota-push.sh <panel-host> [--no-build|--reboot]}"; shift || true
case "${1:-}" in
  --reboot) exec python3 "$here/panelctl.py" reboot "$host" ;;
  --no-build) ;;
  "")
    # shellcheck disable=SC1091
    [ -n "${IDF_PATH:-}" ] || source "$HOME/esp/esp-idf/export.sh" >/dev/null
    (cd "$proj" && idf.py build) ;;
  *) echo "unknown option $1" >&2; exit 2 ;;
esac
exec python3 "$here/panelctl.py" push "$host" --bin "$proj/build/filla_panel.bin"
