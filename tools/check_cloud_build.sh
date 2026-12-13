#!/bin/sh
# Builds the release APK roughly the way the PICO Vibe Lab build service does, to catch anything that
# only works on this machine: from a clean clone of what Git would commit (no local.properties,
# third_party/chiaki-ng or tools/venv), with an empty Gradle home and Maven local repository, and with
# python / perl / node / protoc and friends replaced by commands that fail.
# In a Git repository it checks the committed HEAD (what the build service gets), not the working tree.
# Needs network access to services.gradle.org, Google Maven and Maven Central. KEEP=1 keeps the work dir.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
if [ -z "$SDK" ] && [ -f "$ROOT/local.properties" ]; then
    SDK="$(sed -n 's/^sdk\.dir=//p' "$ROOT/local.properties")"
fi
[ -d "$SDK" ] || { echo "set ANDROID_HOME" >&2; exit 1; }
WORK="$(mktemp -d "${TMPDIR:-/tmp}/xrconsole-cloudcheck.XXXXXX")"

if git -C "$ROOT" rev-parse --git-dir >/dev/null 2>&1; then
    git clone -q --no-hardlinks "$ROOT" "$WORK/src"
else
    # Not a repository yet: commit a snapshot of the tree, filtered by .gitignore, and clone that.
    mkdir "$WORK/stage"
    rsync -a --exclude .gradle --exclude build --exclude app/build --exclude app/.cxx \
        --exclude tools/venv --exclude third_party/chiaki-ng "$ROOT/" "$WORK/stage/"
    git -C "$WORK/stage" init -q
    git -C "$WORK/stage" add -A
    git -C "$WORK/stage" -c user.name=check -c user.email=check@localhost commit -qm snapshot
    git clone -q "$WORK/stage" "$WORK/src"
fi

mkdir "$WORK/blocked"
for tool in python python3 perl node npm npx yarn pnpm bun protoc; do
    printf '#!/bin/sh\necho "cloud build check: %s was called" >&2\nexit 97\n' "$tool" > "$WORK/blocked/$tool"
    chmod +x "$WORK/blocked/$tool"
done

cd "$WORK/src"
for f in local.properties third_party/chiaki-ng tools/venv; do
    [ ! -e "$f" ] || { echo "$f is in the repository; it must not be" >&2; exit 1; }
done
env ANDROID_HOME="$SDK" ANDROID_SDK_ROOT="$SDK" GRADLE_USER_HOME="$WORK/gradle-home" \
    PATH="$WORK/blocked:$PATH" \
    ./gradlew --no-daemon --refresh-dependencies --console=plain -Dmaven.repo.local="$WORK/m2" assembleRelease

APKS="$(find app/build/outputs/apk/release -name '*.apk')"
COUNT="$(printf '%s\n' "$APKS" | grep -c . || true)"
[ "$COUNT" = 1 ] || { echo "expected exactly one release APK, found $COUNT" >&2; exit 1; }
AAPT2="$(ls -d "$SDK"/build-tools/*/aapt2 | tail -1)"
"$AAPT2" dump badging "$APKS" | grep -E "^package:|^sdkVersion|^targetSdkVersion|^native-code"
echo "OK: one release APK built from a clean clone ($(basename "$APKS"))"
if [ "${KEEP:-0}" = 1 ]; then echo "work dir: $WORK"; else rm -rf "$WORK"; fi
