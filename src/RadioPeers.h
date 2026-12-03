// Bridge STA MAC (node firmware sends here instead of broadcasting).
//
// Take this from the bridge's own boot log line:
//   BRIDGE MAC=80:65:99:5B:1C:CC
// and copy it byte for byte (first octet 0x80, NOT 0x50). A wrong first octet
// makes every send fail with TX status=FAIL, because nothing answers at that
// address.
#ifndef BRIDGE_MAC_BYTES
#define BRIDGE_MAC_BYTES 0x80, 0x65, 0x99, 0x5B, 0x1C, 0xCC
#endif

// One MAC per player slot (bridge firmware). Take each value from that node's
// boot log line: NODE MAC=80:65:99:6B:0A:D8 slot=0
#ifndef NODE_MAC_SLOT_0
#define NODE_MAC_SLOT_0 0x80, 0x65, 0x99, 0x6B, 0x0A, 0xD8
#endif


#ifndef NODE_MAC_SLOT_1
#define NODE_MAC_SLOT_1 0x9C, 0xCC, 0x01, 0xC1, 0xCC, 0xD4
#endif


#ifndef NODE_MAC_SLOT_2
#define NODE_MAC_SLOT_2 0x44, 0xB1, 0x76, 0x05, 0x23, 0x5C
#endif

#ifndef NODE_MAC_SLOT_3
#define NODE_MAC_SLOT_3 0x9C, 0xCC, 0x01, 0xC0, 0x42, 0xAC
#endif
