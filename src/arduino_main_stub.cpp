// arduino_main_stub.cpp - supplies the Arduino setup()/loop() entry points for
// the node environment, which does not build src/main.cpp (that is the bridge).
//
// In the bridge environment this file compiles to nothing because ROLE_NODE is
// not defined; src/main.cpp provides setup()/loop() there.

#include <Arduino.h>

#ifdef ROLE_NODE

void nodeSetup();
void nodeLoop();

void setup() { nodeSetup(); }
void loop() { nodeLoop(); }

#endif  // ROLE_NODE
