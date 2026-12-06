#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
#
# Build the Android app without Gradle: javac -> d8 -> aapt2 -> zipalign -> apksigner.
# Usage: android/build.sh OUTPUT.apk [headless|launcher]
#   headless : no app-drawer icon, opens only when the computer connects (default)
#   launcher : same app with a normal launcher icon
set -euo pipefail

OUT=$(realpath -m "${1:-build/evdi-aoa-display-headless.apk}")
VARIANT=${2:-headless}
cd "$(dirname "$0")"

SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/opt/android-sdk}}
# Release builds are reproducible (F-Droid rebuilds them and checks they match
# the published APK): keep these versions pinned.
BT=${BUILD_TOOLS:-$SDK/build-tools/35.0.0}
JAR=${ANDROID_JAR:-$SDK/platforms/android-35/android.jar}
[ -x "$BT/d8" ] || BT=$(ls -d "$SDK"/build-tools/* | sort -V | tail -n1)
[ -f "$JAR" ] || JAR=$(ls -d "$SDK"/platforms/android-* | sort -V | tail -n1)/android.jar
# Signing: set KEYSTORE, KEY_ALIAS, KS_PASS and KEY_PASS for a release key;
# by default a local debug key is created in ~/.android.
KEYSTORE=${KEYSTORE:-$HOME/.android/evdi-aoa-display.jks}
KEY_ALIAS=${KEY_ALIAS:-evdi-aoa}
export KS_PASS=${KS_PASS:-android}
export KEY_PASS=${KEY_PASS:-$KS_PASS}
[ -f "$JAR" ] || { echo "android.jar not found (set ANDROID_HOME)" >&2; exit 1; }

rm -rf build && mkdir -p build/classes build/dex build/res

case "$VARIANT" in
    headless) LAUNCHER='' ;;
    launcher) LAUNCHER='<intent-filter><action android:name="android.intent.action.MAIN" /><category android:name="android.intent.category.LAUNCHER" /></intent-filter>' ;;
    *) echo "unknown variant: $VARIANT" >&2; exit 1 ;;
esac
sed "s|<!--LAUNCHER-->|$LAUNCHER|" AndroidManifest.xml > build/AndroidManifest.xml

javac -nowarn --release 8 -classpath "$JAR" -d build/classes \
    $(find src -name '*.java' | LC_ALL=C sort) 2>&1 | grep -v 'warning: \[options\]' || true
[ -n "$(find build/classes -name '*.class')" ] || { echo "javac failed" >&2; exit 1; }

"$BT/d8" --release --min-api 21 --lib "$JAR" --output build/dex $(find build/classes -name '*.class' | LC_ALL=C sort)

"$BT/aapt2" compile --dir res -o build/res/res.zip
"$BT/aapt2" link -o build/unaligned.apk -I "$JAR" --manifest build/AndroidManifest.xml \
    --min-sdk-version 21 --target-sdk-version 25 build/res/res.zip
# fixed time and mode, so the APK does not depend on when or where it was built
chmod 644 build/dex/classes.dex
TZ=UTC touch -d @1230768000 build/dex/classes.dex
(cd build/dex && TZ=UTC zip -qjX ../unaligned.apk classes.dex)

"$BT/zipalign" -f -p 4 build/unaligned.apk build/aligned.apk

if [ ! -f "$KEYSTORE" ]; then
    mkdir -p "$(dirname "$KEYSTORE")"
    keytool -genkeypair -noprompt -keystore "$KEYSTORE" -storepass "$KS_PASS" -keypass "$KEY_PASS" \
        -alias "$KEY_ALIAS" -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=evdi-aoa-display" >/dev/null
fi
# keep zipalign's layout, so the signed APK is the unsigned one plus the
# signature (F-Droid copies our signature onto its own build to verify it)
"$BT/apksigner" sign --alignment-preserved --ks "$KEYSTORE" --ks-key-alias "$KEY_ALIAS" \
    --ks-pass env:KS_PASS --key-pass env:KEY_PASS \
    --out "$OUT" build/aligned.apk
rm -f "$OUT.idsig"
echo "built $OUT"
