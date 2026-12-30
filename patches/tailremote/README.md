# TailRemote downstream patches

This directory records local, narrowly scoped changes to the vendored TailRemote snapshot.

- `0001-session-audio-test-scheduler-tolerance.patch` adjusts only the `test_session` audio integration test. The longest observed video-packet run remains logged, but the hard `<= 30` packet assertion is removed because the same test thread both drains the peer UDP socket and produces the next synthetic audio packet. OS scheduling can delay that producer independently of the transport. Existing assertions for startup audio delivery, repeated audio delivery, complete video-frame delivery, and total scenario duration remain.

The Linux host CMake fix is an import-completeness correction, not an upstream source patch: `tests/media/media_clock_contract.c` is copied from the supplied TailRemote archive because `linux/CMakeLists.txt` references it as a sibling source file.

The browser viewer changes (on-screen keyboard and gestures) have no separate patch file: the Git history of `upstream/tailremote/web/` is the record, and `upstream/tailremote/UPSTREAM.md` lists the files.

The Meshlyn identity change (program name, ports, folders, web lookup, visible name, update checks off) likewise has no patch file; `upstream/tailremote/UPSTREAM.md` lists the files.
