"""Analyse an ECHO-Net log saved from a FIELD node (ping test and/or alert test).
Usage: python analyze.py field_room3_2hops.log
Log lines used (v2 adds SEARCHING,ms,seq):
  TX,ms,type,id | RX,ms,type,src,relay,id,hops,rssi | RTT,ms,pingId,rtt_us | SUMMARY,ms,sent,received
  ALERT,ms,code,seq,try | DELIVERED,ms,seq,delay_ms,tries | ACKED,ms,seq,delay_ms | FAILED,ms,seq
Packet types: 5 = PING, 6 = PONG."""
import sys


def stats(name, values, unit):
    if not values:
        return
    s = sorted(values)
    print(f"{name:22s}: mean {sum(s)/len(s):.1f} | median {s[len(s)//2]:.1f} | "
          f"p95 {s[int(0.95*(len(s)-1))]:.1f} | max {s[-1]:.1f} {unit}")


pings_sent = 0
rtts_ms, rssi, hops = [], [], []
alert_seqs, delivered, failed, searching = set(), [], set(), set()
deliver_ms, tries, ack_ms = [], [], []
for line in open(sys.argv[1], errors="ignore"):
    p = line.strip().split(",")
    try:
        if p[0] == "TX" and p[2] == "5":
            pings_sent += 1
        elif p[0] == "RTT":
            rtts_ms.append(int(p[3]) / 1000.0)
        elif p[0] == "RX" and p[2] == "6":
            hops.append(int(p[6]))
            if int(p[7]) != 0:
                rssi.append(int(p[7]))
        elif p[0] == "ALERT":
            alert_seqs.add(p[3])
        elif p[0] == "DELIVERED":
            delivered.append(p[2]); deliver_ms.append(float(p[3])); tries.append(int(p[4]))
        elif p[0] == "ACKED":
            ack_ms.append(float(p[3]))
        elif p[0] == "FAILED":
            failed.add(p[2])
        elif p[0] == "SEARCHING":
            searching.add(p[2])
    except (IndexError, ValueError):
        continue                                   # skip damaged lines

if pings_sent:
    print("=== Ping test ===")
    print(f"Pings sent / pongs received : {pings_sent} / {len(rtts_ms)}")
    print(f"Round-trip delivery ratio   : {100.0 * len(rtts_ms) / pings_sent:.1f} %")
    stats("Round-trip time", rtts_ms, "ms")
    if hops:
        print(f"Relays on the return path   : {sum(hops)/len(hops):.2f} (mean)")
    if rssi:
        print(f"RSSI mean                   : {sum(rssi)/len(rssi):.1f} dBm")

if alert_seqs:
    print("\n=== Alert test ===")
    n = len(alert_seqs)
    print(f"Alerts pressed              : {n}")
    print(f"Delivered to the center     : {len(delivered)}  ({100.0*len(delivered)/n:.1f} %)")
    print(f"Failed after all retries    : {len(failed)}")
    print(f"Needed 6+ attempts          : {len(searching)}  (v2 never gives up: it keeps retrying)")
    if tries:
        first = sum(1 for t in tries if t == 1)
        print(f"Delivered on first attempt  : {100.0*first/len(tries):.1f} %   "
              f"mean tries {sum(tries)/len(tries):.2f}")
    stats("Delivery delay", deliver_ms, "ms")
    stats("Time to operator ACK", ack_ms, "ms (includes the operator's reaction time)")

try:
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    if rtts_ms:
        plt.figure(); plt.hist(rtts_ms, bins=20); plt.xlabel("Round-trip time (ms)"); plt.ylabel("Count")
        plt.title("ECHO-Net ping RTT")
        plt.savefig("rtt_hist.png", dpi=150)
        print("Saved rtt_hist.png")
    if deliver_ms:
        plt.figure(); plt.hist(deliver_ms, bins=20); plt.xlabel("Alert delivery delay (ms)"); plt.ylabel("Count")
        plt.title("ECHO-Net alert delivery delay")
        plt.savefig("alert_delay_hist.png", dpi=150)
        print("Saved alert_delay_hist.png")
except ImportError:
    print("(install matplotlib to get histograms: pip install matplotlib)")
