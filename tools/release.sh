#!/usr/bin/env bash
# Publish a release on vumaq/weather32 (public), where boards look for updates: set the new version in
# weather32/version.h, commit, then run this with the notes: tools/release.sh $'- one\n- two'. See uiFramework32/tools/release.sh.
cd "$(dirname "$0")/.."
NAME=weather32 FQBN="esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB" LIBS=lib \
  RELEASES=vumaq/weather32 WHERE="its settings page, under Firmware" exec uiFramework32/tools/release.sh "$@"
