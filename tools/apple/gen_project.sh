#!/bin/sh
# Generate app/Subahibi.xcodeproj from app/project.yml with XcodeGen.
#   SUBAHIBI_TEAM=<your team id> tools/apple/gen_project.sh
# Without SUBAHIBI_TEAM the team id is read from app/.team (one line, not in
# git) when that file exists; the Mac build needs none (it is signed locally).
# Cache the verified XcodeGen release under build/tools.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
VERSION=2.46.0
ARCHIVE_SHA256=4d9e34b62172d645eed6457cac13fc222569974098ef4ee9c3368bedf0196806
TOOLS="$ROOT/build/tools"
is_pinned() {
	[ -x "$1" ] || return 1
	case "$("$1" --version)" in
		"$VERSION"|"Version: $VERSION") return 0 ;;
		*) return 1 ;;
	esac
}
XG="$(command -v xcodegen || true)"
if ! is_pinned "$XG"; then
	XG="$TOOLS/xcodegen-$VERSION/xcodegen/bin/xcodegen"
	if [ ! -x "$XG" ]; then
		mkdir -p "$TOOLS"
		archive="$TOOLS/xcodegen-$VERSION.zip"
		if [ ! -f "$archive" ] || ! printf '%s  %s\n' "$ARCHIVE_SHA256" "$archive" | shasum -a 256 -c --status; then
			curl --fail --silent --show-error --location --output "$archive" \
				"https://github.com/yonaskolb/XcodeGen/releases/download/$VERSION/xcodegen.zip"
		fi
		printf '%s  %s\n' "$ARCHIVE_SHA256" "$archive" | shasum -a 256 -c
		unzip -q -o "$archive" -d "$TOOLS/xcodegen-$VERSION"
	fi
fi
if ! is_pinned "$XG"; then
	echo "Expected XcodeGen $VERSION at $XG" >&2
	exit 1
fi
if [ -z "${SUBAHIBI_TEAM:-}" ] && [ -f "$ROOT/app/.team" ]; then
	SUBAHIBI_TEAM="$(tr -d ' \n' < "$ROOT/app/.team")"
fi
export SUBAHIBI_TEAM="${SUBAHIBI_TEAM:-}"
"$XG" generate --spec "$ROOT/app/project.yml" --project "$ROOT/app"
