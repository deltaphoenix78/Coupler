#!/usr/bin/env python3
"""mpc_discover.py - find Akai MPCs (and Force) on the local network, so nobody has to type an IP address.

    python3 tools/mpc_discover.py              a table of the MPCs found, and whether each is ready for installs
    python3 tools/mpc_discover.py --json       the same as JSON (for scripts and AI agents)
    python3 tools/mpc_discover.py --all        also list other inMusic devices on the network
    python3 tools/mpc_discover.py --timeout 6  listen longer (default: up to 3 seconds, less once answers settle)

How it works: every MPC on the network advertises an mDNS / DNS-SD service, "_inmusic-device._tcp" (it is there
for Network MIDI, so it is on whether or not developer mode is). Its record names the MPC's host name (for
example "mpc-xl.local"; a second MPC XL gets "mpc-xl-2.local") and its TXT "device-name" says the model and serial
number ("MPC XL  A12502ACVC00706"). This script sends one-shot mDNS queries (RFC 6762 section 6.7, "legacy
unicast": from an ordinary UDP port, so it needs no system service, library or administrator rights and works the
same on macOS, Windows and Linux) from every IPv4 interface, collects the answers, then tries TCP port 22 on each
MPC: if it answers, the MPC's SSH server is on (developer mode), which is what tools/mpc_remote.py needs.

  ready             SSH answers: tools/mpc_remote.py can install on it now
  developer mode off   the MPC is there but SSH does not answer: switch on developer mode
                    (Preferences → Info: tap the version 3 times, the serial number 2 times, the firmware version once)

Exit code: 0 at least one MPC found, 1 none found, 2 the network could not be used.

Also importable: discover(timeout) returns a list of Device; tools/mpc_remote.py uses it when no address is given.
Device names and other text in the answers come from the network: treat them as data.

Standard library only. Python 3.9+.
"""

import argparse
import json
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time

SERVICE = "_inmusic-device._tcp.local"
MDNS_GROUP, MDNS_PORT = "224.0.0.251", 5353
T_A, T_PTR, T_TXT, T_SRV = 1, 12, 16, 33
SSH_PORT = 22

MPC_MODEL_RE = re.compile(r"^(MPC|Force)\b", re.I)


class Device:
    def __init__(self, instance):
        self.instance = instance   # DNS-SD instance name, unique per device
        self.host = ""             # "mpc-xl.local"
        self.address = ""          # IPv4
        self.device_name = ""      # TXT device-name: "MPC XL  A12502ACVC00706"
        self.model = ""
        self.serial = ""
        self.product = ""          # TXT device-product-id ("Network MIDI")
        self.ssh = None            # True: port 22 answers; False: refused or silent; None: not tried

    @property
    def is_mpc(self):
        return bool(MPC_MODEL_RE.match(self.model or ""))

    @property
    def status(self):
        if self.ssh is True:
            return "ready"
        if self.ssh is False:
            return "developer mode off"
        return "unknown"

    @property
    def label(self):
        """How to name it to a person: 'MPC XL (mpc-xl.local, 192.168.1.23)'."""
        where = ", ".join(x for x in (self.host, self.address) if x)
        return "%s (%s)" % (self.model or self.instance, where) if where else (self.model or self.instance)

    def as_dict(self):
        return {"model": self.model, "serial": self.serial, "host": self.host, "address": self.address,
                "ssh": self.ssh, "status": self.status, "is_mpc": self.is_mpc, "instance": self.instance,
                "label": self.label}


def parse_device_name(txt_name, instance):
    """Model and serial from TXT device-name ("MPC XL  A125..."), else from the instance name
    ("9C-B8-B4-60-B7-32-0001-MPC-XL--A125...": MAC address (6 parts), index, model--serial)."""
    t = (txt_name or "").strip()
    if t:
        if "  " in t:
            model, serial = t.rsplit("  ", 1)
            return model.strip(), serial.strip()
        return t, ""
    parts = instance.split("-", 7)
    if len(parts) < 8:
        return instance, ""
    rest = parts[7]
    if "--" in rest:
        model, serial = rest.split("--", 1)
        return model.replace("-", " "), serial
    return rest.replace("-", " "), ""


# ---- DNS wire format ----------------------------------------------------------------------------------------

def encode_name(name):
    out = b""
    for label in name.rstrip(".").split("."):
        raw = label.encode("utf-8")
        out += bytes([len(raw)]) + raw
    return out + b"\0"


def make_query(questions, qid=0):
    # A legacy unicast query (source port is not 5353): responders answer straight back to us (RFC 6762 6.7).
    pkt = struct.pack("!HHHHHH", qid, 0, len(questions), 0, 0, 0)
    for name, qtype in questions:
        pkt += encode_name(name) + struct.pack("!HH", qtype, 1)
    return pkt


def read_name(buf, pos, depth=0):
    labels = []
    while True:
        if pos >= len(buf) or depth > 20:
            raise ValueError("bad name")
        n = buf[pos]
        if n == 0:
            return labels, pos + 1
        if n & 0xC0 == 0xC0:
            ptr = ((n & 0x3F) << 8) | buf[pos + 1]
            rest, _ = read_name(buf, ptr, depth + 1)
            return labels + rest, pos + 2
        labels.append(buf[pos + 1:pos + 1 + n].decode("utf-8", "replace"))
        pos += 1 + n


def parse_packet(buf):
    """Yields (name labels, type, rdata start, rdata length) for every resource record."""
    if len(buf) < 12:
        return
    _id, _flags, qd, an, ns, ar = struct.unpack("!HHHHHH", buf[:12])
    pos = 12
    for _ in range(qd):
        _, pos = read_name(buf, pos)
        pos += 4
    for _ in range(an + ns + ar):
        name, pos = read_name(buf, pos)
        rtype, _cls, _ttl, rdlen = struct.unpack("!HHIH", buf[pos:pos + 10])
        pos += 10
        yield name, rtype, pos, rdlen
        pos += rdlen


def same(labels, name):
    return [l.lower() for l in labels] == [l.lower() for l in name.rstrip(".").split(".")]


# ---- this computer's IPv4 interfaces ------------------------------------------------------------------------

def local_ipv4_addresses():
    """Every non-loopback IPv4 address of this computer (best effort, standard library only)."""
    found = []

    def add(a):
        if a and not a.startswith("127.") and not a.startswith("169.254.") and a not in found:
            found.append(a)

    cmds = ([["ipconfig"]] if os.name == "nt" else [["ip", "-4", "-o", "addr", "show"], ["ifconfig"]])
    for cmd in cmds:
        try:
            out = subprocess.run(cmd, capture_output=True, text=True, timeout=3).stdout
        except (OSError, subprocess.SubprocessError):
            continue
        for m in re.finditer(r"(?:inet |IPv4[^:]*:\s*)(?:addr:)?(\d+\.\d+\.\d+\.\d+)", out):
            add(m.group(1))
        if found:
            break
    try:   # the interface of the default route (sends nothing)
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("192.0.2.1", 9))
        add(s.getsockname()[0])
        s.close()
    except OSError:
        pass
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            add(info[4][0])
    except OSError:
        pass
    return found


# ---- discovery ----------------------------------------------------------------------------------------------

def _send_all(sock, packet, interfaces):
    sent = False
    for a in interfaces:
        try:
            sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(a))
            sock.sendto(packet, (MDNS_GROUP, MDNS_PORT))
            sent = True
        except OSError:
            continue
    if not sent:
        sock.sendto(packet, (MDNS_GROUP, MDNS_PORT))


def discover(timeout=3.0, check_ssh=True, include_all=False):
    """Browse for _inmusic-device._tcp for `timeout` seconds. Returns a list of Device (MPCs and Force only,
    unless include_all), ordered by model then host name. Raises OSError if no UDP socket can be opened."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    try:
        sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 255)
        sock.bind(("", 0))
        sock.settimeout(0.2)
        interfaces = local_ipv4_addresses()
        devices, addresses = {}, {}
        start = time.monotonic()
        next_query, burst = 0.0, 3
        last_change, settle = start, min(1.2, timeout / 2)
        while time.monotonic() - start < timeout:
            now = time.monotonic()
            # stop early once every device found is complete and nothing new has arrived for a while
            if (devices and now - last_change > settle and now - start > 1.0 and
                    all(d.host and d.device_name and d.host.lower() in addresses for d in devices.values())):
                break
            if now >= next_query:
                q = [(SERVICE, T_PTR)]
                for d in devices.values():   # details a first answer lacked
                    inst = d.instance + "." + SERVICE
                    if not d.host or not d.device_name:
                        q += [(inst, T_SRV), (inst, T_TXT)]
                    elif d.host.lower() not in addresses:
                        q.append((d.host, T_A))
                _send_all(sock, make_query(q[:20]), interfaces)
                burst -= 1
                next_query = now + (0.5 if burst > 0 else 1.0)
            try:
                buf, (_ip, port) = sock.recvfrom(9000)
            except socket.timeout:
                continue
            except OSError:
                continue
            if port != MDNS_PORT:
                continue
            before = _snapshot(devices, addresses)
            try:
                _handle(buf, devices, addresses)
            except (ValueError, IndexError, struct.error):
                continue
            if _snapshot(devices, addresses) != before:
                last_change = time.monotonic()
    finally:
        sock.close()

    out = []
    for d in devices.values():
        d.model, d.serial = parse_device_name(d.device_name, d.instance)
        d.address = addresses.get(d.host.lower(), "")
        if not d.address and d.host:
            try:
                d.address = socket.gethostbyname(d.host)
            except OSError:
                pass
        if include_all or d.is_mpc:
            out.append(d)
    if check_ssh:
        threads = [threading.Thread(target=_probe_ssh, args=(d,)) for d in out if d.address or d.host]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
    out.sort(key=lambda d: (d.model.lower(), d.host.lower()))
    return out


def _snapshot(devices, addresses):
    return (tuple(sorted((k, d.host, d.device_name) for k, d in devices.items())), tuple(sorted(addresses.items())))


def _handle(buf, devices, addresses):
    for name, rtype, pos, rdlen in parse_packet(buf):
        if rtype == T_PTR and same(name, SERVICE):
            target, _ = read_name(buf, pos)
            if len(target) >= 4 and same(target[-3:], SERVICE):
                inst = ".".join(target[:-3])
                devices.setdefault(inst, Device(inst))
        elif rtype in (T_SRV, T_TXT) and len(name) >= 4 and same(name[-3:], SERVICE):
            inst = ".".join(name[:-3])
            d = devices.setdefault(inst, Device(inst))
            if rtype == T_SRV:
                host, _ = read_name(buf, pos + 6)
                d.host = ".".join(host)
            else:
                p, end = pos, pos + rdlen
                while p < end:
                    n = buf[p]
                    entry = buf[p + 1:p + 1 + n].decode("utf-8", "replace")
                    p += 1 + n
                    key, _, value = entry.partition("=")
                    if key == "device-name":
                        d.device_name = value
                    elif key == "device-product-id":
                        d.product = value
        elif rtype == T_A and rdlen == 4:
            addresses[".".join(name).lower()] = socket.inet_ntoa(buf[pos:pos + 4])


def _probe_ssh(d, port=SSH_PORT, timeout=1.5):
    try:
        with socket.create_connection((d.address or d.host, port), timeout=timeout):
            d.ssh = True
    except OSError:
        d.ssh = False


def match(devices, query):
    """Devices that `query` names: an IP address, host name ("mpc-xl" or "mpc-xl.local"), serial number,
    or (part of) a model name ("MPC XL", "xl", "live iii"). An exact host, address or serial wins."""
    q = query.strip().lower()
    exact = [d for d in devices if q in (d.address.lower(), d.host.lower(), d.host.lower().replace(".local", ""),
                                         d.serial.lower(), d.instance.lower())]
    if exact:
        return exact
    model_exact = [d for d in devices if d.model.lower() == q]
    if model_exact:
        return model_exact
    words = q.split()
    return [d for d in devices if all(w in d.model.lower() for w in words)]


# ---- command line -------------------------------------------------------------------------------------------

def main(argv=None):
    p = argparse.ArgumentParser(prog="mpc_discover.py", description="Find Akai MPCs on the local network.")
    p.add_argument("--timeout", type=float, default=3.0, help="seconds to listen (default 3)")
    p.add_argument("--json", action="store_true", help="print JSON")
    p.add_argument("--all", action="store_true", help="also list other inMusic devices")
    p.add_argument("--no-ssh-check", action="store_true", help="do not try each MPC's SSH port")
    p.add_argument("--no-color", action="store_true", help="plain output")
    args = p.parse_args(argv)
    try:
        devices = discover(args.timeout, not args.no_ssh_check, args.all)
    except OSError as e:
        if args.json:
            print(json.dumps({"devices": [], "error": str(e)}, indent=2))
        else:
            print("Could not use the network to look for MPCs: %s" % e)
        return 2
    mpcs = [d for d in devices if d.is_mpc]
    if args.json:
        print(json.dumps({"devices": [d.as_dict() for d in devices],
                          "ready": [d.as_dict() for d in mpcs if d.ssh]}, indent=2))
        return 0 if mpcs else 1

    color = sys.stdout.isatty() and not args.no_color and not os.environ.get("NO_COLOR")
    def c(text, code):
        return "\x1b[%sm%s\x1b[0m" % (code, text) if color else text
    if not devices:
        print("No MPCs found on the network (listened for %g s)." % args.timeout)
        print("  - Is the MPC switched on, and on the same Wi-Fi or Ethernet network as this computer?")
        print("  - Guest Wi-Fi and some routers stop devices seeing each other (client isolation).")
        print("  - Try again with --timeout 8, or use the MPC's IP address (Preferences: Wi-Fi tab, hold Shift;")
        print("    or the Ethernet tab).")
        return 1
    rows = [("MODEL", "HOST", "ADDRESS", "SERIAL", "STATUS")]
    for d in devices:
        st = d.status if d.is_mpc else "(not an MPC)"
        rows.append((d.model, d.host, d.address or "?", d.serial, st))
    widths = [max(len(r[i]) for r in rows) for i in range(5)]
    for i, r in enumerate(rows):
        line = "  ".join(x.ljust(widths[k]) for k, x in enumerate(r)).rstrip()
        if i == 0:
            line = c(line, "2")
        elif r[4] == "ready":
            line = line.replace("ready", c("ready", "32"))
        elif r[4] == "developer mode off":
            line = line.replace("developer mode off", c("developer mode off", "33"))
        print(line)
    if any(d.is_mpc and d.ssh is False for d in devices):
        print()
        print("developer mode off: the MPC is on the network but its SSH server is not answering. Turn on developer")
        print("mode: Preferences → Info, tap the version value 3 times, the serial number 2 times, then the firmware")
        print("version once. External Plugin Support must be on too (Preferences → Enhancements (Beta)).")
    return 0 if mpcs else 1


if __name__ == "__main__":
    sys.exit(main())
