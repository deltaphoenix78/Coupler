# Lanes Panel Test

A throwaway test for Lanes 2 (not a finished plugin). It finds every synth and sequencer on every drive, writes one
touch skin that holds all of their own panels into its own `Plugin Skins/TUI.json` (the original is kept as
`TUI.base.json`), and lets the **A Panel** and **B Panel** knobs pick which plugin's panel the **A** and **B** tabs show.
Nothing is loaded or played; the panel's controls move stand-in parameters only.

The **Status** knob's text is the report (also written to `panel-test.txt` in the plugin folder). Images are pointed
at the other plugins' folders, alternately by relative path (`[rel]`) and absolute path (`[abs]`), to learn which one
the MPC accepts.

Licence: MIT.
