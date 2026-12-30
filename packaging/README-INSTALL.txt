HNCoop - cooperative multiplayer for Hello Neighbor 1
====================================================

Requirements
------------
  * Hello Neighbor 1 (any UE4.27 build)
  * UE4SS installed into the game (dwmapi.dll proxy + UE4SS.dll)

Install
-------
1. Extract this archive.
2. Copy the "HNCoop" folder into:

       <Game>/Binaries/Win64/Mods/HNCoop/

   so the DLL ends up at:

       <Game>/Binaries/Win64/Mods/HNCoop/dlls/main.dll

3. Edit "<Game>/Binaries/Win64/Mods/mods.txt" and make sure it contains:

       HNCoop : 1

4. Start the game.

Playing co-op
-------------
  HOST  : press F9   -> starts a listen server on port 7777
                       (the co-op UDP side-channel listens on 7778)
  JOIN  : put the host's IP into "ip.txt" (next to the game exe),
          then press F10.

  F11 disconnects / returns to single-player.

  ip.txt is created automatically with 127.0.0.1 the first time F10 is
  pressed. For Radmin VPN, put your partner's Radmin IP there.

Notes
-----
  * The host must forward TCP/UDP 7777 and UDP 7778 if playing over the
    internet; on a LAN or Radmin VPN no forwarding is needed.
  * Both players must run the same version of this mod.
  * The mod syncs door/window/lock state, item pickups, the Neighbor's
    chase target and player catches.
