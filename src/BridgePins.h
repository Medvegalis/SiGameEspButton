// BridgePins.h - optional local buttons wired to the bridge board itself.
//
// BRIDGE_LOCAL_BUTTONS is a comma separated list of "slot:pin" pairs, e.g.
// "0:9,1:10". Override it from the command line (see platformio.ini):
//
//   pio run -e bridge -t upload
//       --project-option 'build_flags=-D BRIDGE_LOCAL_BUTTONS="0:9"'
//
// The default is no local buttons; presses then come only from ESP-NOW nodes.
#pragma once

#ifndef MAX_LOCAL_BUTTONS
#define MAX_LOCAL_BUTTONS 8
#endif

#ifndef BRIDGE_LOCAL_BUTTONS
#define BRIDGE_LOCAL_BUTTONS ""
#endif
