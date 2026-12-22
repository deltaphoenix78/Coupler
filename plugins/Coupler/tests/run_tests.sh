#!/bin/sh
# End-to-end test for Coupler on a Linux computer (run from the SDK root):
#   sh "plugins/Coupler/tests/run_tests.sh"
# Builds Coupler, Pulse Seq (a VST MIDI-out test sequencer) and the SDK's Simple Synth, puts them in a fake
# "VST2 Plugins" folder and runs coupler_test (chain, proxies, favorites and the skin they build, save/restore, pads).
# With the ALSA headers installed (libasound2-dev) it also builds Port Seq, a sequencer that sends on its own ALSA port
# like STROBE or Euclid, and runs that test against a small in-process stand-in for the ALSA sequencer (mock_alsa).
set -e
SDK=$(pwd); P="$SDK/plugins/Coupler"; D="${TMPDIR:-/tmp}/coupler-drive/VST2 Plugins"
python3 tools/build.py "$P"
python3 tools/build.py "$P/tests/PulseSeq" --no-ui
python3 tools/build.py examples/SimpleSynth
rm -rf "$D"; mkdir -p "$D"
add() {
  name=$(basename "$1"); cp -r "$1" "$D/"; mkdir -p "$D/$name/VST/native"; cp "$2" "$D/$name/VST/native/"
  python3 -c 'import json,sys; p=sys.argv[1]; d=json.load(open(p)); d["file-native"]=sys.argv[2]; json.dump(d,open(p,"w"),indent=2)' \
    "$D/$name/plugin.json" "VST/native/$(basename "$2")"
}
add "$P/build/deltaphoenix78 - VST - Coupler" "$P/build/native/coupler.so"
add "$P/tests/PulseSeq/build/deltaphoenix78 - VST - Pulse Seq" "$P/tests/PulseSeq/build/native/pulse-seq.so"
add "$SDK/examples/SimpleSynth/build/MPC SDK Examples - VST - Simple Synth" "$SDK/examples/SimpleSynth/build/native/simple-synth.so"
# A second drive (picked up through LANES_PLUGIN_ROOTS, as the MPC's other drives are through /proc/mounts) holding a
# synth whose name starts lower-case, and a "Plugin Manager" utility on the first drive that must stay out of the list.
D2="${TMPDIR:-/tmp}/coupler-drive2/VST2 Plugins"; rm -rf "$D2"; mkdir -p "$D2"
cp -r "$D/MPC SDK Examples - VST - Simple Synth" "$D2/Other - VST - aardvark Synth"
python3 -c 'import json,sys; p=sys.argv[1]; d=json.load(open(p)); d["name"]="aardvark Synth"; json.dump(d,open(p,"w"),indent=2)' \
  "$D2/Other - VST - aardvark Synth/plugin.json"
cp -r "$D/deltaphoenix78 - VST - Pulse Seq" "$D/Akai - VST - Plugin Manager"
python3 -c 'import json,sys; p=sys.argv[1]; d=json.load(open(p)); d["name"]="Plugin Manager"; d["category"]="Utility"; json.dump(d,open(p,"w"),indent=2)' \
  "$D/Akai - VST - Plugin Manager/plugin.json"
export LANES_PLUGIN_ROOTS="$D2"
if [ -f /usr/include/alsa/asoundlib.h ]; then
  F="$D/deltaphoenix78 - VST - Port Seq"; mkdir -p "$F/VST/native" "$P/build/mock_alsa"
  c++ -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -I"$SDK/framework" "$P/tests/PortSeq/src/PortSeq.cpp" -ldl -o "$F/VST/native/port-seq.so"
  printf '{"name":"Port Seq","manufacturer":"deltaphoenix78","format":"vst2","kind":"instrument","uid":"DpPs","numInputs":0,"numOutputs":2,"file-native":"VST/native/port-seq.so"}' > "$F/plugin.json"
  c++ -std=c++17 -O1 -fPIC -shared "$P/tests/mock_alsa/mock_alsa.cpp" -o "$P/build/mock_alsa/libasound.so.2"
  export LD_LIBRARY_PATH="$P/build/mock_alsa${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
c++ -std=c++17 -O1 -I"$SDK/framework" "$P/tests/coupler_test.cpp" -ldl -lpthread -o "$P/build/coupler_test"
c++ -std=c++17 -O1 -I"$SDK/framework" "$P/tests/midi_fx_test.cpp" -o "$P/build/midi_fx_test"
c++ -std=c++17 -O1 "$P/tests/count_in_test.cpp" -o "$P/build/count_in_test"
set +e
"$P/build/coupler_test" "$D/deltaphoenix78 - VST - Coupler/VST/native/coupler.so"; rc=$?
# a second process is a new MPC run: the favorite saved above now has its panel in the skin
"$P/build/coupler_test" "$D/deltaphoenix78 - VST - Coupler/VST/native/coupler.so" --restart || rc=1
set -e
# the skin Coupler wrote (with a favorite's panel in it) must still pass the SDK's checks
python3 tools/validate.py "$D/deltaphoenix78 - VST - Coupler" | tail -1
"$P/build/midi_fx_test" > /dev/null || rc=1
"$P/build/count_in_test" > /dev/null || rc=1
exit $rc
