#!/bin/bash
# Builds tiivoo-ota as a tiny .app so macOS grants Bluetooth access (one-time prompt on first run).
set -euo pipefail
cd "$(dirname "$0")"
swiftc -O -o tiivoo-ota tiivoo-ota.swift
rm -rf tiivoo-ota.app && mkdir -p tiivoo-ota.app/Contents/MacOS
cp tiivoo-ota tiivoo-ota.app/Contents/MacOS/
cat > tiivoo-ota.app/Contents/Info.plist <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>tiivoo-ota</string>
<key>CFBundleIdentifier</key><string>local.toovii.ota</string>
<key>CFBundleName</key><string>tiivoo-ota</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>LSUIElement</key><true/>
<key>NSBluetoothAlwaysUsageDescription</key><string>Send firmware to the Tiivoo-2.</string>
</dict></plist>
PLIST
codesign --force --sign - --deep tiivoo-ota.app
echo "Built tiivoo-ota.app. Run: ./tiivoo-ota.app/Contents/MacOS/tiivoo-ota <MAC> probe"
