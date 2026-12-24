#!/bin/bash
# The Android app without Gradle, on Linux or WSL: libmain.so (cmake/Linux.cmake with the NDK), SDL3's Java and ours.
#   SDL_SRC   SDL3's source (its android-project Java)     SDL_LIB   the prebuilt libSDL3.so (arm64-v8a)
#   BUILD     the CMake build folder                       OUT       where the APK goes
#   KEYSTORE / KEYSTORE_PASS / KEY_ALIAS   the signing key (else a debug key made in OUT)
#   DEBUGGABLE=1   adb run-as works (test builds)
set -e
HERE=$(cd "$(dirname "$0")" && pwd); APP=$HERE/app; SRC=$(cd "$HERE/.." && pwd)
SDK=${ANDROID_SDK:-/opt/android-sdk}; NDK=${ANDROID_NDK:-/opt/android-ndk-r27c}
BT=$SDK/build-tools/34.0.0; JAR=$SDK/platforms/android-34/android.jar
STRIP=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip
VER=$(sed -n 's/.*AM_VERSION_STR *"\([0-9.]*\)".*/\1/p' "$SRC/src/am_version.h" | head -1)
IFS=. read -r a b c <<< "$VER"; CODE=$((a * 10000 + b * 100 + c))
rm -rf "$OUT/stage" "$OUT/classes" "$OUT/gen"; mkdir -p "$OUT/stage/lib/arm64-v8a" "$OUT/classes" "$OUT/gen"
$BT/aapt2 compile --dir "$APP/res" -o "$OUT/res.zip"
$BT/aapt2 link -I "$JAR" --manifest "$APP/AndroidManifest.xml" --version-code $CODE --version-name "$VER" \
    ${DEBUGGABLE:+--debug-mode} -o "$OUT/unsigned.apk" --java "$OUT/gen" "$OUT/res.zip" --auto-add-overlay
javac -nowarn --release 11 -cp "$JAR" -d "$OUT/classes" $(find "$SDL_SRC/android-project/app/src/main/java" "$APP/java" "$OUT/gen" -name '*.java') \
    2> "$OUT/javac.log" || { cat "$OUT/javac.log"; exit 1; }
$BT/d8 --release --min-api 29 --lib "$JAR" --output "$OUT/stage" $(find "$OUT/classes" -name '*.class')
for l in "$BUILD/libmain.so" "$BUILD/libamimport.so" "$SDL_LIB"; do $STRIP --strip-debug -o "$OUT/stage/lib/arm64-v8a/$(basename "$l")" "$l"; done
(cd "$OUT/stage" && python3 -m zipfile -c ../add.zip classes.dex lib >/dev/null && python3 - <<'PY'
import zipfile
with zipfile.ZipFile('../unsigned.apk', 'a', zipfile.ZIP_DEFLATED) as z, zipfile.ZipFile('../add.zip') as a:
    for n in a.namelist():
        if not n.endswith('/'): z.writestr(n, a.read(n))
PY
)
$BT/zipalign -p -f 4 "$OUT/unsigned.apk" "$OUT/aligned.apk"
if [ -z "$KEYSTORE" ]; then
    KEYSTORE=$OUT/debug.keystore; KEYSTORE_PASS=android; KEY_ALIAS=amdebug
    [ -f "$KEYSTORE" ] || keytool -genkeypair -keystore "$KEYSTORE" -storepass android -keypass android -alias amdebug \
        -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Auto Modellista Recomp debug" > /dev/null 2>&1
fi
$BT/apksigner sign --ks "$KEYSTORE" --ks-pass "pass:$KEYSTORE_PASS" --ks-key-alias "$KEY_ALIAS" --out "$OUT/automodellista.apk" "$OUT/aligned.apk"
ls -la "$OUT/automodellista.apk"
