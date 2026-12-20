# panel_sweep

Offline check that a favorite's own panel works inside Coupler: every parameter its skin uses must reach the hosted
plugin. For each plugin folder (its real `Plugin Skins`, with `stub.so` standing in for the binary: N parameters named
`X<n>`) it writes a favorites file, starts Coupler (which merges the skin), loads the plugin on the Sequencer slot,
moves every proxy the panel uses and reads the value back from the stub. It also runs `tools/validate.py` on the
merged skin and reports errors that the plugin's own skin does not have.

    # plugin folders under $T/plugins/<id>/<Maker> - VST - <Name>/ (from the release zips, without the .so files)
    sed -n 9,124p plugins/Coupler/tests/coupler_test.cpp > $T/tool/rack.inc
    c++ -std=c++17 -O1 -fPIC -shared -Iframework stub.cpp -o $T/tool/stub.so
    c++ -std=c++17 -O1 -Iframework -I$T/tool sweep.cpp -ldl -lpthread -o $T/tool/sweep
    python3 run.py [id ...]

Paths in run.py assume T=/tmp/sweep and the SDK at /home/user/lanes; edit them for another machine.
2026-12-20, Coupler 2.4.1: all 28 sequencers in the Open MPC catalog map completely (MPC CHORD TRACK 2 has one
parameter used only as a replacementStrings key, which Coupler drops by design).
