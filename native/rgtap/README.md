# rgtap — CarPlay route guidance tap (stage 2, not installed yet)

MyTube's split screen draws its own turn-by-turn card from the iAP2 route guidance messages the phone sends over
CarPlay (0x5201 update, 0x5202 maneuver, 0x5204 lanes; `native/driveview-d/rg.js` parses them). On the head unit those
messages are decoded only inside the `carplay` process (Cinemo). BMW's own carplay already asks the phone for them (its
cluster turn box), so nothing has to be requested: they only have to be copied out.

`librgtap.so` does that when it is preloaded into carplay:

- it defines Cinemo's exported `NmeIAP2Message::Decode(const unsigned char*, int)`
  (`_ZN14NmeIAP2Message6DecodeEPKhi`), passes every call to the real one unchanged (all six integer argument
  registers, the RAX:RDX return as it came back, unwind tables for a C++ exception), then
- copies the message to driveview-d's receiver as one UDP datagram on `127.0.0.1:42160`
  (`MTRG | 1 | kind | pid | message`, after a hello naming the hooked symbol).

It never reads the message itself: the kernel copies it into the datagram (`sendmsg`), so a pointer that is not one
fails with `EFAULT` instead of a signal. Only a process named `carplay` sends anything (`MYTUBE_RG_COMM`).

## Status

**Not built into the service package and not armed by driveview-d 0.1.11.** That release probes the car read-only
(`rg.probe`: which Cinemo object defines `Decode`, which imports it, carplay's unit and preloads) and shows the result as
one line (`RG carplay … | dec … | …`). A later release arms this library only when the probe of a real iDrive 7 shows
the symbol defined in one Cinemo object and imported by another (so the loader's interposition reaches the calls), with
a crash guard that turns it off after a failed carplay start, alongside Maps on cluster's own carplay preload.

The approach (hook `Decode`, parse 0x52xx elsewhere) is the one
[nivanikov/EntryNav2-CarPlay-Cluster](https://github.com/nivanikov/EntryNav2-CarPlay-Cluster) (BMW EntryNav2) and
[luka-dev/mib2q-carplay-rgi](https://github.com/luka-dev/mib2q-carplay-rgi) (Audi MIB2) use on their Cinemo builds.
No code of theirs is in this folder.

## Test on the build host

```sh
RGTAP_TMP=/an/exec-able/dir node native/rgtap/test/test_rgtap.js
```

Builds the library with the car's flags (glibc symbol versions up to 2.17, no fortify or stack protector), preloads it
into a test `carplay` that calls a stand-in `Decode` through the PLT, and checks the return values, an exception passing
through, a non-pointer, another process name, and the datagrams parsed by `rg.js`'s receiver.
