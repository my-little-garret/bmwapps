// SPDX-License-Identifier: GPL-3.0-or-later
// A stand-in for Cinemo's NmeIAP2Message::Decode (the mangled name rgtap takes), in a library of its own so the call
// from the program goes through the PLT as carplay's calls into Cinemo do. It returns len * 2 (+ the first byte when
// asked to read it), throws for len 7777, and never reads a pointer it is told not to (len 999).
struct NmeIAP2Message {
    int Decode(const unsigned char *data, int len);
    long pad[4];
};
int NmeIAP2Message::Decode(const unsigned char *data, int len) {
    if (len == 7777) throw 42;
    if (len == 999) return len * 2;
    return len * 2 + data[0];
}
