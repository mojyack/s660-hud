#!/bin/sh
# fetch-orbis-apk.sh: download the latest Orbis Guide app (com.pasoya.orbis.free) APK from APKPure.
#
# Usage:
#   fetch-orbis-apk.sh <output.apk>
#
# The operator permits our use of its data on condition of no redistribution:
# keep the APK (and the TSV made from it by orbis-tsv.py) out of git, e.g. under ~/build/s660-mapdata/.
set -eu

OUTPUT=${1:?usage: fetch-orbis-apk.sh <output.apk>}
URL="https://d.apkpure.com/b/APK/com.pasoya.orbis.free?version=latest"

curl -fL --retry 3 -A "Mozilla/5.0 (X11; Linux x86_64)" -o "$OUTPUT.tmp" "$URL"
unzip -l "$OUTPUT.tmp" assets/tsv/tPointSensor.tsv >/dev/null || { echo "not the expected APK: $OUTPUT.tmp" >&2; exit 1; }
mv "$OUTPUT.tmp" "$OUTPUT"
echo "$OUTPUT"
