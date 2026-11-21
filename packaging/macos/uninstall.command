#!/bin/bash
# Removes the MAX Engines VST3s and Audio Units.
echo "Removing MAX Engines (your password may be asked for)..."
sudo rm -rf /Library/Audio/Plug-Ins/VST3/MAX\ *.vst3 /Library/Audio/Plug-Ins/Components/MAX\ *.component
rm -rf ~/Library/Audio/Plug-Ins/VST3/MAX\ *.vst3 ~/Library/Audio/Plug-Ins/Components/MAX\ *.component
sudo pkgutil --forget com.maxaudio.engines.vst3 >/dev/null 2>&1
sudo pkgutil --forget com.maxaudio.engines.au >/dev/null 2>&1
killall -9 AudioComponentRegistrar >/dev/null 2>&1
echo "Done."
