# Lanes Panel Test 1.1

A throwaway test for Lanes 2 (not a finished plugin). **A Panel** lists every synth and sequencer on every drive that
has a touch panel. A second after you settle on one, that plugin's panel (and only that one) is written into this
plugin's own `Plugin Skins/TUI.json` (the original is kept as `TUI.base.json`; "None" puts it back). Remove the plugin
from the track and add it again (or restart the MPC) and the **A** tabs (F2, press again for more pages) show it.
**Images** picks how its pictures are found: by relative path (same drive only) or absolute path. The panel's controls
move stand-in parameters only; nothing is loaded or played.

Version 1.0 put every installed plugin's panel into one skin; with 48 plugins it froze the MPC, because the MPC loads
every picture in a skin, hidden or not. Lanes 2 will therefore only hold the panels of the plugins in its slots.

Licence: MIT.
