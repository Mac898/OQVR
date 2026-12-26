# netguard

Keeps programs that are not ours away from the USB root shell. That shell gives root without a password at `10.42.0.2:23`,
and every program that shares the system's network could reach it from inside the headset. Steam, games and SteamVR for
Steam Link share it, so each of their units has two protections:

| In the unit | Effect |
|---|---|
| `ExecStartPre=+/usr/bin/oqvr-netguard` | the unit does not start unless the [network filter](../ssh/README.md) is loaded with the rule that lets only root send to the shell's address. The journal says what was found |
| `IPAddressDeny=10.42.0.2` | systemd drops every packet between the unit and that address, with or without the filter. Needs `CONFIG_CGROUP_BPF`; without it systemd only warns |

The launchers `oqvr-games` and `oqvr-steamvr` run `oqvr-netguard` first too, so that the refusal shows on the terminal.

**For new units and services:**

- A unit for foreign code has `PrivateNetwork=yes`, or both lines above.
- `127.0.0.0/8` stays open to these programs, because SteamVR and Steam use it. A service that gives root rights without a
  password must not listen there; use a Unix socket with mode 0600.
