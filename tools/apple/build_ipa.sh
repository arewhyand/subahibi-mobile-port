#!/bin/bash
# Build an unsigned .ipa for Sideloadly / AltStore, which sign it with your
# own Apple ID when they install it.
#
#   tools/apple/build_ipa.sh [ios|tvos|visionos]     (default ios)
#
# The result is build/Subahibi-<platform>.ipa.  No game data goes into it.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PLATFORM="${1:-ios}"
ARCH=()
case "$PLATFORM" in
	ios) DEST="generic/platform=iOS"; PRODUCTS="Release-iphoneos"; ARCH=(ARCHS=arm64 ONLY_ACTIVE_ARCH=NO) ;;
	tvos) DEST="generic/platform=tvOS"; PRODUCTS="Release-appletvos" ;;
	visionos) DEST="generic/platform=visionOS"; PRODUCTS="Release-xros" ;;
	*) echo "usage: $0 [ios|tvos|visionos]" >&2; exit 2 ;;
esac
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
mkdir -p "$ROOT/build"
LOG="$ROOT/build/xcode-$PLATFORM.log"
"$ROOT/tools/apple/gen_project.sh" > /dev/null
if ! xcodebuild -project "$ROOT/app/Subahibi.xcodeproj" -scheme Subahibi -configuration Release \
	-destination "$DEST" -derivedDataPath "$ROOT/build/dd-ipa" \
	CODE_SIGNING_ALLOWED=NO CODE_SIGNING_REQUIRED=NO CODE_SIGN_IDENTITY= \
	"${ARCH[@]}" build > "$LOG" 2>&1; then
	tail -n 80 "$LOG" >&2
	echo "Full Xcode log: $LOG" >&2
	exit 1
fi
STAGE="$(mktemp -d "$ROOT/build/ipa-$PLATFORM.XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$STAGE/Payload"
cp -R "$ROOT/build/dd-ipa/Build/Products/$PRODUCTS/Subahibi.app" "$STAGE/Payload/"
(cd "$STAGE" && zip -qry Subahibi.ipa Payload)
if [ "$PLATFORM" = ios ]; then
	python3 "$ROOT/tools/apple/verify_ipa.py" "$STAGE/Subahibi.ipa"
fi
mv -f "$STAGE/Subahibi.ipa" "$ROOT/build/Subahibi-$PLATFORM.ipa"
echo "wrote build/Subahibi-$PLATFORM.ipa"
