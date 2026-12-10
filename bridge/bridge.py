#!/usr/bin/env python3
"""PhoneHAT spike: serve the phone page over HTTPS and receive motion samples over WSS.

Measures what matters before we write any QNX code:
  - samples per second actually delivered by the phone
  - gaps between samples (jitter)
  - round-trip time phone -> laptop -> phone (pings)
  - the full loop: a swing is detected here and the phone plays a drum hit
Every sample is logged to spike_log.csv for the evidence tables.
"""
import asyncio, json, os, ssl, statistics, sys, time, socket
from http import HTTPStatus
import websockets

PORT = int(os.environ.get("PORT", "8443"))
HERE = os.path.dirname(os.path.abspath(__file__))
PAGE = open(os.path.join(HERE, "phone.html"), "rb").read()
QNX = os.environ.get("QNX_ADDR")  # later: "ip:port" of the QNX receiver (UDP)
HIT_G = float(os.environ.get("HIT_G", "2.2"))  # swing threshold in g
udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM) if QNX else None
qnx_addr = (QNX.split(":")[0], int(QNX.split(":")[1])) if QNX else None
if udp:
    udp.bind(("0.0.0.0", 0)); udp.setblocking(False)
clients = set()      # connected phones
sent_t = {}          # seq -> time the sample was forwarded to QNX
qnx_loop = []        # ms from forwarding a sample to receiving QNX's HIT for it

def on_udp():
    """QNX decided a hit: relay it to the phone(s)."""
    while True:
        try:
            data, _ = udp.recvfrom(256)
        except (BlockingIOError, InterruptedError):
            return
        parts = data.decode(errors="replace").split()
        if len(parts) >= 3 and parts[0] == "HIT":
            t = sent_t.get(int(parts[1]))
            if t is not None:
                qnx_loop.append(1000 * (time.monotonic() - t))
            msg = json.dumps({"type": "hit", "g": float(parts[2]), "src": "qnx"})
            for ws in list(clients):
                asyncio.ensure_future(ws.send(msg))

async def page(path, headers):
    if headers.get("Upgrade", "").lower() == "websocket":
        return None
    return HTTPStatus.OK, [("Content-Type", "text/html; charset=utf-8"), ("Cache-Control", "no-store")], PAGE

async def handler(ws, path=None):
    peer = ws.remote_address
    print(f"phone connected from {peer[0]}", flush=True)
    clients.add(ws)
    log = open(os.path.join(HERE, "spike_log.csv"), "a")
    arrivals, rtts, last_hit, n = [], [], 0.0, 0
    t_report = time.monotonic()
    try:
        async for raw in ws:
            now = time.monotonic()
            m = json.loads(raw)
            if m.get("type") == "ping":
                await ws.send(json.dumps({"type": "pong", "t": m["t"]})); continue
            if m.get("type") == "rtt":
                rtts.append(m["ms"]); continue
            if m.get("type") != "m":
                continue
            n += 1
            arrivals.append(now)
            ax, ay, az = m["a"]
            g = (ax * ax + ay * ay + az * az) ** 0.5 / 9.81
            ra, rb, rg = (m.get("g") or [0, 0, 0])[:3]
            log.write(f"{time.time():.4f},{m['seq']},{m['t']:.2f},{ax:.3f},{ay:.3f},{az:.3f},{rb:.2f},{rg:.2f},{ra:.2f}\n")
            if udp:
                gx, gy, gz = (m.get("g") or [0, 0, 0])[:3]   # rotationRate alpha(z), beta(x), gamma(y) deg/s
                udp.sendto(f"{m['seq']},{m['t']:.2f},{ax:.3f},{ay:.3f},{az:.3f},{gy:.2f},{gz:.2f},{gx:.2f}".encode(), qnx_addr)
                sent_t[m["seq"]] = now
                if len(sent_t) > 4000:
                    sent_t.pop(next(iter(sent_t)))
            elif g > HIT_G and now - last_hit > 0.15:
                last_hit = now
                await ws.send(json.dumps({"type": "hit", "g": round(g, 2)}))
            if now - t_report >= 2.0:
                gaps = [1000 * (b - a) for a, b in zip(arrivals, arrivals[1:])]
                rate = (len(arrivals) - 1) / (arrivals[-1] - arrivals[0]) if len(arrivals) > 1 else 0
                line = f"rate {rate:5.1f}/s"
                if gaps:
                    gs = sorted(gaps)
                    line += f" | gap ms p50 {statistics.median(gs):5.1f} p95 {gs[int(.95*(len(gs)-1))]:6.1f} max {gs[-1]:6.1f}"
                if qnx_loop:
                    qs = sorted(qnx_loop)
                    line += f" | qnx hit loop ms p50 {statistics.median(qs):5.2f} max {qs[-1]:6.2f} (n={len(qs)})"
                    qnx_loop.clear()
                if rtts:
                    rs = sorted(rtts)
                    line += f" | rtt ms p50 {statistics.median(rs):5.1f} p95 {rs[int(.95*(len(rs)-1))]:6.1f}"
                print(line, flush=True)
                await ws.send(json.dumps({"type": "stats", "text": line}))
                arrivals, rtts, t_report = arrivals[-1:], [], now
    except websockets.ConnectionClosed:
        pass
    finally:
        clients.discard(ws)
        log.close()
        print(f"phone disconnected after {n} samples", flush=True)

async def main():
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(os.path.join(HERE, "cert.pem"), os.path.join(HERE, "key.pem"))
    async with websockets.serve(handler, "0.0.0.0", PORT, ssl=ctx, process_request=page, max_size=2**16):
        if udp:
            asyncio.get_running_loop().add_reader(udp.fileno(), on_udp)
        print(f"PhoneHAT spike listening on https://0.0.0.0:{PORT}  (forwarding to QNX: {QNX or 'off'})", flush=True)
        await asyncio.Future()

if __name__ == "__main__":
    asyncio.run(main())
