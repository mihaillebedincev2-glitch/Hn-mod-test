# HNCoop tests

Standalone checks for the HNCoop plugin. None of them need the game, UE4SS or
Windows; only a C++20 compiler.

## Quick run

```sh
./run_tests.sh
```

Runs every test below plus a syntax check of all plugin sources against the
stub headers in `stub/` and `uestub/`.

## Test files

| File | What it covers |
|---|---|
| `prod_test.cpp` | Links the **real** `src/NetTransport.cpp` (against `stub/` winsock): packet encode/decode round-trip, StateFlags, truncation/hostile-input rejection, name hashing, sequence assignment, duplicate suppression |
| `statesync_test.cpp` | Stage-3 packets: `StateSync` full-state snapshots, every flag combination, `PlayerCaught`/`PlayerRespawn`/`NeighborTarget`, enum distinctness, protocol-version byte, dedup of repeated syncs |
| `netcodec_test.cpp` | Self-contained mirror of the wire format, so the byte layout can be reviewed in one place |
| `ipfile_test.cpp` | `src/IpFileParser.h`: `ip.txt` parsing (bare address, `address:port`, comments, blank lines, bad/out-of-range ports, hostnames, the shipped template) |

## Stub directories

| Directory | Purpose |
|---|---|
| `stub/` | Minimal `winsock2.h` / `ws2tcpip.h` so `NetTransport.cpp` compiles on a non-Windows host. The functions are no-ops, so nothing here can open a real socket. |
| `uestub/` | Minimal stand-ins for the UE4SS + UEPseudo headers the plugin includes (`Unreal/UObject.hpp`, `Unreal/UObjectGlobals.hpp`, `Mod/CppUserModBase.hpp`, `String/StringType.hpp`, ...). They exist only so `clang++ -fsyntax-only` can type-check the plugin sources without the real UE4SS dependency tree, which is a git submodule that is not materialized in this repo. |

The stubs mirror the *verified* API surface (signatures taken from the UE4SS
sources in `../include/UE4SS`), so a syntax check against them catches
mismatches in the plugin code — for example the non-const `GetClassPrivate()`
and `GetName()` declarations, and `RC::FromCharTypePtr` constness.

## Important limitation

The stubs are a **type-check** aid, not a test of runtime behaviour: nothing in
`uestub/` implements any Unreal logic. Behaviour of the plugin itself
(target selection, respawn, state application) can only be verified in the game.

Building the real DLL additionally needs the MSVC toolchain and a UE4SS checkout
with its submodules present:

```sh
cmake -B build -DUE4SS_ROOT=/path/to/UE4SS
cmake --build build --config Release
```
