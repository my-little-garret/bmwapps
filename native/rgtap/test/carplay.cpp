// SPDX-License-Identifier: GPL-3.0-or-later
// The test's "carplay": calls NmeIAP2Message::Decode through the PLT with a route guidance message, a message as a
// static member would get it, a pointer that is none, and a length that makes Decode throw. Prints what came back.
#include <cstdio>
#include <cstring>
struct NmeIAP2Message {
    int Decode(const unsigned char *data, int len);
    long pad[4];
};
// a 0x5201 RouteGuidanceUpdate: state 1, distance to the maneuver 430 m
static const unsigned char UPDATE[] = { 0x40, 0x40, 0x00, 0x13, 0x52, 0x01,
    0x00, 0x05, 0x00, 0x01, 0x01,
    0x00, 0x08, 0x00, 0x0a, 0x00, 0x00, 0x01, 0xae };
int main() {
    NmeIAP2Message m;
    memset(&m, 0, sizeof m);
    int bad = 0;
    int r = m.Decode(UPDATE, sizeof UPDATE);
    if (r != (int)sizeof UPDATE * 2 + 0x40) { std::printf("FAIL return %d\n", r); bad++; }
    r = m.Decode(reinterpret_cast<const unsigned char *>(0x1234), 999);   // not a pointer: never read by Decode or the tap
    if (r != 1998) { std::printf("FAIL return for a non-pointer %d\n", r); bad++; }
    try {
        m.Decode(UPDATE, 7777);
        std::printf("FAIL no exception\n");
        bad++;
    } catch (int e) {
        if (e != 42) { std::printf("FAIL exception %d\n", e); bad++; }
    }
    r = m.Decode(UPDATE, sizeof UPDATE);
    if (r != (int)sizeof UPDATE * 2 + 0x40) { std::printf("FAIL return after the exception %d\n", r); bad++; }
    std::printf(bad ? "FAILED\n" : "calls ok\n");
    return bad;
}
