# ssh

Root SSH to the headset over Wi-Fi, and the network filter that guards it. The bundle has a static dropbear and nft, the
script `oqvr-ssh` and the filter's rules. It holds no keys: the app keeps the user's public key, the headset's host key
and the root password's hash and sends them at each launch ([user guide](../../docs/user-guide.md#network)).

| File | What |
|---|---|
| `oqvr-ssh` | loads the filter, starts and stops SSH; its header describes every command |
| `wlan0-in.nft.in` | the filter's rules |
| `localoptions.h` | what is built into dropbear: ed25519 keys and password logins, no forwarding of any kind |
| `SOURCES`, `bundle.py`, `in-container.sh` | the pinned sources, the bundle, and a build for the PC |

## Who can get in

The filter is loaded on every boot before the USB shell listens and before any Wi-Fi module loads. Without it Wi-Fi
stays off.

- **On Wi-Fi**, only new SSH connections and server discovery answers get in, and only from the headset's own subnet and
  up to four extra private subnets set in the app. Everything else is dropped, the USB shell's port included. The headset's
  own subnet is taken as the network gives it: where that hands out public addresses, public addresses get in.
- **Over IPv6** nothing gets in but what gives the headset its address (neighbour and router messages, DHCPv6 answers).
  SSH is on IPv4 only.
- **Passwords** work only once the user has set one; root is locked otherwise. Each address gets 120 new connections
  at once, then 60 a minute, with three guesses each. The app's 12 random digits hold out for thousands of years at that rate. A
  common word or a date does not, whatever its length.
- **On the headset itself**, no program can connect to the SSH server. A game could otherwise try passwords there unpaced.
- **On the USB cable**, only the PC's own address (10.42.0.1) reaches the USB shell, which is root without a password. The
  shell checks the address too, so this holds even if the filter did not load.

### Machines behind the PC

The filter cannot tell a virtual machine or container from the PC if its traffic leaves with the PC's own address (NAT).
If you run any that you do not trust with the headset, add this on the PC. It is gone after the PC's reboot.

```sh
sudo nft 'table inet oqvr_usb { chain forward { type filter hook forward priority 0; ip daddr 10.42.0.2 counter drop; }; }'
```

A container that uses the PC's own network is not stopped by it.

## Using it

Put the host key line the app shows into a `known_hosts` file, then use any SSH client, or `tools/dev`:

```sh
OQVR_DEV_TRANSPORT=ssh OQVR_DEV_HOST=<address> OQVR_DEV_SSH_KEY=<private key> \
	OQVR_DEV_SSH_KNOWN_HOSTS=<known_hosts file> tools/dev status
```

On the headset, `oqvr-ssh status` shows the filter, the server and what was dropped. `oqvr-ssh return` goes back to
Android when no cable is connected. For your own build, the recipe's `OQVR_SSH_HOST_NET` sets the subnet that may
connect; `lease`, the default, takes the one Wi-Fi joins.

## Order and teardown

Load the filter (`oqvr-ssh filter`) before the first Wi-Fi module.

The return to Android needs no teardown. To turn Wi-Fi off by hand, use the USB shell and keep this order
(`A='--allow modules.allow'`, the list [made from your build](../../tools/README.md#module-allowlist)):

```sh
tools/dev sh '/tmp/oqvr/ssh/bin/oqvr-ssh down'
tools/dev sh 'systemctl stop oqvr-wifi.service; ip addr flush dev wlan0'
tools/dev sh 'ip link set wlan0 down'
tools/dev sh "dmesg | grep -c 'context fault'"
tools/dev mod-unload ath11k_pci $A
tools/dev mod-unload pci-pwrctrl-pwrseq $A
tools/dev sh "dmesg | grep -E 'link park|link not parked' | tail -n 2; dmesg | grep -c 'context fault'"
```

- **Unload `pci-pwrctrl-pwrseq` only after `ath11k_pci` is gone.** The other order cuts the chip's power under a live
  link. If `ath11k_pci` does not unload, leave both loaded.
- Never unload `phy-qcom-qmp-pcie`.
- Expect `link parked (L2/L3 Ready: ready)` and the same count of context faults before and after. After a `link park: ...
  failed` line, or if the count of context faults keeps rising, send nothing else to the Wi-Fi chip and return to Android.
