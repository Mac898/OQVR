# ssh

Root SSH to the headset over Wi-Fi, with a key or the password the user set, behind an ingress filter on `wlan0`.
The bundle (`oqvr-ssh.tar.xz`) holds a static dropbear, a static nft, the `oqvr-ssh` script and the rule set. It holds
no keys. The bring-up's `net` and `ssh` stages run these steps at boot ([docs/initramfs.md](../../docs/initramfs.md)).

```
userspace/ssh/build.sh bin                            # sources (sha256-checked), static aarch64 + x86_64 binaries
HOST_NET=192.168.1.0/24 userspace/ssh/build.sh bundle # -> userspace/ssh/out/oqvr-ssh.tar.xz
```

Needs `podman` with qemu binfmt for arm64, `curl`, Python 3, and network access to the upstream release sites and the
Alpine mirror. `SOURCES` pins the dropbear, libmnl, libnftnl and nftables tarballs by sha256; the build runs in
`alpine:3.24` pinned by digest.

- dropbear (`localoptions.h`): ed25519 keys only. Password logins are built in, but `oqvr-ssh up` passes `-s` (keys
  only) unless root's shadow entry holds a SHA-512 crypt hash. The bring-up installs that hash from the one the user
  set. Root is locked otherwise, and blank passwords (`-B`) are never allowed. PAM, TCP/stream/agent/X11 forwarding,
  SFTP and on-device host-key creation are compiled out, so no command-line flag can turn them back on.
- `wlan0-in.nft.in` with `HOST_NET` filled in: on `wlan0`, replies to connections the headset opened, new SSH from
  `HOST_NET`, multicast DNS answers from `HOST_NET` to the mDNS group (UDP 5353 to 224.0.0.251:5353, for the
  streaming client's server discovery) and DHCP replies get in. Everything else is dropped, including the telnet
  shell's port and ICMP echo. Nothing is forwarded to or from `wlan0`. `usb0` and `lo` are not touched.
  `share/wlan0-in.list` is the table as nft lists it after loading (listed by the x86_64 nft in a rootless
  container's own network namespace; `bundle.py --nft` runs a build-host nft of the same source in a private user
  and network namespace instead, as the Yocto recipe `meta-oqvr/recipes-oqvr/oqvr-ssh` does). `oqvr-ssh filter`
  compares the live table against it.
- `HOST_NET` is the subnet allowed to connect; `oqvr-ssh up` routes it via the Wi-Fi gateway unless it is on the
  `wlan0` subnet. It must not overlap the USB link (10.42.0.0/24).
- `HOST_NET=lease` builds no subnet in: the rule accepts new SSH from the addresses in a set `lan`, empty when loaded.
  `oqvr-ssh up GW [SRC ...]` puts the leased `wlan0` subnet into it, plus each extra source subnet given (for a PC on
  another routed subnet of the same network), and routes each source that is off the `wlan0` subnet via `GW`.
  A source must be a subnet (no host bits), prefix 8..32, inside 10.0.0.0/8, 172.16.0.0/12 or 192.168.0.0/16, and
  clear of the USB link; one bad source refuses the whole `up` before anything changes.
  A source only adds addresses that may open new TCP connections to port 22 (dropbear, bound to the `wlan0`
  address) and send multicast DNS answers to the mDNS group. The group is link-local, so only hosts on the `wlan0`
  link reach it. A source cannot open any other port: no rule accepts port 23 or anything else from any address. It
  cannot admit a public address, touch `usb0` or forwarding, or change a rule. `oqvr-ssh up` and `oqvr-ssh status`
  check that the live table, with the set's elements taken out, equals the built listing, and that the set holds
  exactly what `up` put there. `oqvr-ssh down` empties the set and removes the routes.

## Keys

Made on the host, never on the headset. With the x86_64 `dropbearkey` from `build.sh bin`:

```
umask 077; mkdir ssh-key
userspace/ssh/out/bin/x86_64/dropbearkey -t ed25519 -f ssh-key/host_ed25519
ssh-keygen -t ed25519 -f ~/.ssh/quest2
echo "no-port-forwarding,no-agent-forwarding,no-X11-forwarding $(cat ~/.ssh/quest2.pub)" > ssh-key/authorized_keys
echo "quest2 $(userspace/ssh/out/bin/x86_64/dropbearkey -y -f ssh-key/host_ed25519 | grep '^ssh-ed25519')" \
	> ~/.ssh/quest2_known_hosts
```

`ssh-key/` goes to `/tmp/oqvr/ssh-key` on the headset (RAM only); `oqvr-ssh down` deletes it again. Pack it for the
transfer with `tar -cJf rootfs/out/oqvr-ssh-key.tar.xz ssh-key`.

## Wi-Fi firmware

ath11k loads three files from `/lib/modules/<release>/firmware/ath11k/QCA6390/hw2.0/` (the kernel command line points
`firmware_class.path` there). Take them from your own headset. Android keeps them on the `modem` partition, which
it mounts read-only at `/vendor/firmware_mnt`; `image/qca6390/` there holds `amss20.bin`, `m3.bin` and
`bdwlan.elf` with its split sections. Reading it needs a root adb shell.

| ath11k file | from the headset |
|---|---|
| `amss.bin` | `/vendor/firmware_mnt/image/qca6390/amss20.bin` |
| `m3.bin` | `/vendor/firmware_mnt/image/qca6390/m3.bin` |
| `board.bin` | `/vendor/firmware_mnt/image/qca6390/bdwlan.elf` |

The chip reports board id 0xff, for which the Android driver picks `bdwlan.elf`; the `bdwlan.eNN` files are for
other board ids. The board file comes with the Android update, so it is the same on every headset with that build.
Leave out `regdb.bin` (ath11k never asks for it on QCA6390) and `board-2.bin`: ath11k reads `board-2.bin` before
`board.bin`, and the linux-firmware one holds board data for other QCA6390 designs. The linux-firmware `amss.bin`
and `m3.bin` have not been tried on the headset.

The files go into the module tarball that `tools/dev mod-fetch` unpacks, next to the modules from
`kernel/build.sh`:

```
REL=$(ls out/modules/lib/modules)
FW=out/modules/lib/modules/$REL/firmware/ath11k/QCA6390/hw2.0
mkdir -p $FW
adb pull /vendor/firmware_mnt/image/qca6390/amss20.bin $FW/amss.bin
adb pull /vendor/firmware_mnt/image/qca6390/m3.bin $FW/m3.bin
adb pull /vendor/firmware_mnt/image/qca6390/bdwlan.elf $FW/board.bin
tar -C out/modules -czf rootfs/out/modules-$REL.tar.gz lib
sha256sum rootfs/out/modules-$REL.tar.gz       # the --sha for mod-fetch
```

## Network credentials

A plain `wpa_supplicant.conf` with one network block. WPA2-PSK with CCMP, on 2.4 and 5 GHz, has been tested.
Make it on the host and delete the `#psk="..."` comment line `wpa_passphrase` writes, so the file holds the derived
key and not the passphrase:

```
mkdir -m 700 ~/oqvr-wifi
wpa_passphrase 'network name' > ~/oqvr-wifi/wpa_supplicant.conf     # reads the passphrase from stdin
sed -i '/^\s*#psk=/d' ~/oqvr-wifi/wpa_supplicant.conf
chmod 600 ~/oqvr-wifi/wpa_supplicant.conf
```

```
network={
	ssid="network name"
	psk=<64 hex digits>
}
```

The headset reads it once into RAM inside stage 2 and deletes it as soon as wpa_supplicant has started.

## Bring-up

Everything below runs over the USB link, with `tools/serve-usb.py` serving `rootfs/out/` (stage 2, the module
tarball, `oqvr-ssh.tar.xz` copied from `userspace/ssh/out/`, `oqvr-ssh-key.tar.xz`). `A='--allow kernel/modules-allow.txt'`.
Stop at the first step that does not print what it should.

1. Stage 2 (it carries wpa_supplicant and the lease script) and the modules:
   `tools/dev s2-up`, `tools/dev mod-fetch $REL --sha <tarball sha256>`.
2. The bundle and the keys into `/tmp/oqvr`:
   ```
   tools/dev sh 'cd /tmp/oqvr && wget -q http://10.42.0.1:8000/oqvr-ssh.tar.xz && xzcat oqvr-ssh.tar.xz | tar -x && rm oqvr-ssh.tar.xz && sha256sum -c -s ssh/SHA256SUMS && echo OK'
   tools/dev sh 'cd /tmp/oqvr && umask 077 && wget -q http://10.42.0.1:8000/oqvr-ssh-key.tar.xz && xzcat oqvr-ssh-key.tar.xz | tar -x && rm oqvr-ssh-key.tar.xz && echo OK'
   ```
3. The filter, before anything can answer on `wlan0`. Go on only after `OQVR_SSH_FILTER_OK`:
   ```
   for m in nfnetlink nf_tables nf_defrag_ipv4 nf_defrag_ipv6 nf_conntrack nft_ct; do tools/dev mod-load $m $A || break; done
   tools/dev sh '/tmp/oqvr/ssh/bin/oqvr-ssh filter'
   ```
4. The radio, in this order (`pci-pwrctrl-pwrseq` powers the chip, `ath11k_pci` boots its firmware):
   ```
   for m in phy-qcom-qmp-pcie pci-pwrctrl-pwrseq rfkill cfg80211 libarc4 mac80211 qmi_helpers mhi qrtr qrtr-mhi michael_mic ath11k ath11k_pci; do tools/dev mod-load $m $A || break; done
   tools/dev sh 'ls /sys/class/net; dmesg | grep ath11k | tail -n 8'
   ```
   Expect `wlan0`, `chip_id 0x0 chip_family 0xb board_id 0xff`, a `fw_version` line and no `failed to fetch board`.
5. Associate. On the host, serve the credential directory alone and stop the server after the first command:
   `tools/serve-usb.py --port 8005 --dir ~/oqvr-wifi`.
   ```
   tools/dev s2 'umask 077 && mkdir -p /run/wifi && wget -q -O /run/wifi/wpa.conf http://10.42.0.1:8005/wpa_supplicant.conf && echo OK'
   tools/dev s2 'wpa_supplicant -B -D nl80211 -i wlan0 -c /run/wifi/wpa.conf -C /run/wpa_supplicant; echo rc=$?; rm -f /run/wifi/wpa.conf; rmdir /run/wifi'
   tools/dev s2 'wpa_cli -p /run/wpa_supplicant -i wlan0 status | grep wpa_state'
   ```
   Repeat the last line until `wpa_state=COMPLETED` (a few seconds).
6. The lease. The script sets the address and nothing else (no default route, no DNS, so `usb0` keeps its routes)
   and prints the gateway:
   ```
   tools/dev s2 'udhcpc -i wlan0 -n -q -t 5 -T 3 -s /usr/local/share/udhcpc/wlan-lease.script; cat /run/wlan-lease.gw'
   ```
7. `tools/dev sh '/tmp/oqvr/ssh/bin/oqvr-ssh up GW'` with that gateway (with `HOST_NET=lease`, any extra source subnets
   after it: `up GW 192.168.20.0/24`). It refuses unless the filter is live as built,
   `wlan0` has exactly one IPv4 address, the gateway is on its subnet and both keys are in `/tmp/oqvr/ssh-key`. Then it
   installs the route to `HOST_NET` and `authorized_keys`, and starts dropbear on `<wlan0 address>:22`, bound to
   `wlan0`.
8. On the host: `OQVR_DEV_TRANSPORT=ssh OQVR_DEV_HOST=<wlan0 address> OQVR_DEV_SSH_KEY=~/.ssh/quest2
   OQVR_DEV_SSH_KNOWN_HOSTS=~/.ssh/quest2_known_hosts tools/dev status`.

`oqvr-ssh status` shows the filter, dropbear, the listeners, the route and the drop counters. Every `oqvr-ssh` subcommand
prints `OQVR_SSH_*` lines and exits 0 or 1.

## Teardown

Over USB, in this order:

```
tools/dev sh '/tmp/oqvr/ssh/bin/oqvr-ssh down'
tools/dev s2 'wpa_cli -p /run/wpa_supplicant -i wlan0 terminate; ip -4 addr flush dev wlan0'
tools/dev sh 'ip link set wlan0 down'
tools/dev sh "dmesg | grep -c 'context fault'"
tools/dev mod-unload ath11k_pci $A
tools/dev mod-unload pci-pwrctrl-pwrseq $A
tools/dev sh "dmesg | grep -E 'link park|link not parked' | tail -n 2; dmesg | grep -c 'context fault'"
```

- `oqvr-ssh down` stops dropbear (it ends SSH sessions), removes the route, `authorized_keys` and the keys. The filter
  stays loaded.
- Unload `pci-pwrctrl-pwrseq` only after `ath11k_pci` is gone. The power cut parks the PCIe link first, and only when
  no driver is bound to the chip; the other order drops the rails under a live link. If `ath11k_pci` does not unload,
  leave both loaded: the chip stays powered until the reset that returns to Android. Never unload
  `phy-qcom-qmp-pcie`.
- Expect `link parked (L2/L3 Ready: ready)` and the same `context fault` count as before the unload, also 10 s
  later. After `link park: host init failed` or `link park: Root Complex setup failed`, or a count that keeps rising,
  send nothing else to the PCIe side and return to Android.
- Then `tools/dev s2-down` (it refuses while wpa_supplicant still runs in stage 2) and `tools/dev return-android`.

`oqvr-ssh return` ends a session with the cable out: it detaches, runs the same teardown (`oqvr-ssh down`, wpa_supplicant
and udhcpc stopped, `wlan0` down, `ath11k_pci`, then `pci_pwrctrl_pwrseq` only if that worked), logs each step to the
kernel log and requests the init's warm return to Android.
