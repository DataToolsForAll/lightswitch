# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Lightswitch contributors
"""Simulated smart lights, for working on Lightswitch/lighting/net without owning any: a WLED strip, a
Hue bridge with two lamps, Nanoleaf panels and a Govee light, all at one address. Prints what each is
told. Python 3.9 or later, nothing to install; the Hue bridge also needs openssl.exe on PATH (Git for
Windows brings one) for its certificate.

    python smart-lights-sim.py                     on 127.0.0.1, for test programs
    python smart-lights-sim.py --address <this PC's own address on the home network>

Lightswitch itself accepts no 127.x address. With the PC's own one, type it under Smart lights, "Not
found? Its address": the first kind that answers is offered, so choose one with --only wled, hue,
nanoleaf or govee. (Lightswitch and a simulated Govee light on the same PC share UDP port 4002 only for
as long as Lightswitch waits for an answer: this script never binds it.)

    --refuse      nobody presses the button: pairing goes on until it is given up
    --silent 20   answers nothing for 20 seconds, once, 20 seconds after the start (an unplugged light)
    --all         prints every question, not only what changes something
    --hue-port .. and the like: other ports, for tests

It stands in for what lighting/net/Protocols.hpp says about the four protocols (sources and licenses
there); it is no reference for them."""
import argparse, http.server, json, os, socket, ssl, struct, subprocess, sys, tempfile, threading, time

parser = argparse.ArgumentParser(description="Simulated smart lights for Lightswitch")
parser.add_argument("--address", default="127.0.0.1")
parser.add_argument("--only", choices=["wled", "hue", "nanoleaf", "govee"])
parser.add_argument("--refuse", action="store_true")
parser.add_argument("--all", action="store_true")
parser.add_argument("--silent", type=float, default=0)
for name, port in (("wled", 80), ("wled-udp", 21324), ("hue", 443), ("nanoleaf", 16021), ("nanoleaf-udp", 60222), ("govee-scan", 4001),
                   ("govee-answer", 4002), ("govee-control", 4003)):
    parser.add_argument(f"--{name}-port", type=int, default=port)
args = parser.parse_args()
started = time.time()
KEY = "simulatedkey0123456789"
BRIDGE = "001788fffe000001"
say_lock = threading.Lock()


def say(who, what):
    with say_lock:
        print(f"{time.time() - started:7.2f}  {who:9} {what}", flush=True)


def silent():
    return args.silent and 20 <= time.time() - started < 20 + args.silent


def merge(into, change):
    for key, value in change.items():
        if isinstance(value, dict) and isinstance(into.get(key), dict):
            merge(into[key], value)
        else:
            into[key] = value


wled = {"state": {"on": True, "bri": 128},
        "info": {"ver": "0.15.0", "name": "Simulated strip", "mac": "a0b1c2000001", "udpport": args.wled_udp_port, "live": False,
                 "leds": {"count": 60}}}
wled_live_until = 0.0


def lamp(number, name, points):
    light = {"id": f"00000000-0000-4000-8000-00000000000{number}", "type": "light", "metadata": {"name": name}, "on": {"on": True},
             "dimming": {"brightness": 40.0}, "color_temperature": {"mirek": 366, "mirek_valid": True},
             "color": {"xy": {"x": 0.4578, "y": 0.41}, "gamut": {"red": {"x": 0.6915, "y": 0.3083}, "green": {"x": 0.17, "y": 0.7},
                                                              "blue": {"x": 0.1532, "y": 0.0475}}},
             "effects": {"status": "no_effect"}}
    if points:
        light["gradient"] = {"points": [], "points_capable": points}
    return light


lamps = {l["id"]: l for l in (lamp(1, "Simulated lamp", 0), lamp(2, "Simulated gradient strip", 5))}
panels = {"name": "Simulated panels", "serialNo": "S00000001", "model": "NL42", "state": {
    "on": {"value": True}, "brightness": {"value": 60}, "colorMode": "effect", "hue": {"value": 0}, "sat": {"value": 0}, "ct": {"value": 4000}},
    "effects": {"select": "Northern Lights", "effectsList": ["Northern Lights", "Forest"]},
    "panelLayout": {"globalOrientation": {"value": 0}, "layout": {"positionData": [
        {"panelId": 10 + i, "x": 100 * i, "y": 0, "o": 0, "shapeType": 7} for i in range(5)]}}}
govee = {"onOff": 1, "brightness": 50, "color": {"r": 255, "g": 160, "b": 60}, "colorTemInKelvin": 0}


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    who = ""
    asked = 0

    def log_message(self, *_):
        pass

    def answer(self, status, body=None):
        data = b"" if body is None else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def handle_any(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
        if silent():
            time.sleep(args.silent)
            self.close_connection = True
            return
        if body or self.command != "GET" or args.all:
            say(self.who, f"{self.command} {self.path.replace(KEY, '<key>')} {body}")
        try:
            change = json.loads(body) if body else {}
        except ValueError:
            return self.answer(400)
        self.respond(change)

    do_GET = do_PUT = do_POST = do_DELETE = handle_any


class Wled(Handler):
    who = "WLED"

    def respond(self, change):
        if self.path == "/json/state" and self.command == "POST":
            merge(wled["state"], change)
            return self.answer(200, {"success": True})
        wled["info"]["live"] = time.time() < wled_live_until
        self.answer(200, wled) if self.path == "/json/si" else self.answer(404)


class Hue(Handler):
    who = "Hue"

    def respond(self, change):
        if self.path == "/api/0/config":
            return self.answer(200, {"name": "Simulated bridge", "bridgeid": BRIDGE.upper(), "modelid": "BSB002"})
        if self.path == "/api" and self.command == "POST":
            Hue.asked += 1  # (the button is "pressed" by the third time it asks)
            if args.refuse or Hue.asked < 3:
                return self.answer(200, [{"error": {"type": 101, "address": "", "description": "link button not pressed"}}])
            return self.answer(200, [{"success": {"username": KEY}}])
        if self.headers.get("hue-application-key") != KEY:
            return self.answer(403)
        base = "/clip/v2/resource/light"
        if self.path == base:
            return self.answer(200, {"errors": [], "data": list(lamps.values())})
        light = lamps.get(self.path[len(base) + 1:]) if self.path.startswith(base + "/") else None
        if not light:
            return self.answer(404, {"errors": [{"description": "Not Found"}], "data": []})
        if self.command == "PUT":
            change.pop("dynamics", None)
            if "color" in change or "gradient" in change:
                light["color_temperature"] = {"mirek": None, "mirek_valid": False}
            effect = change.pop("effects", {}).get("effect")
            if effect:
                light["effects"]["status"] = effect
            merge(light, change)
        self.answer(200, {"errors": [], "data": [light]})


class Nanoleaf(Handler):
    who = "Nanoleaf"

    def respond(self, change):
        if self.path == "/api/v1/new":
            Nanoleaf.asked += 1
            return self.answer(403) if args.refuse or Nanoleaf.asked < 3 else self.answer(200, {"auth_token": KEY})
        base = f"/api/v1/{KEY}"
        if not self.path.startswith(base):
            return self.answer(401)
        path = self.path[len(base):].strip("/")
        if self.command == "DELETE":
            return self.answer(204)
        if self.command == "PUT" and path == "state":
            merge(panels["state"], change)
            return self.answer(204)
        if self.command == "PUT" and path == "effects":
            panels["effects"]["select"] = change.get("select", "*ExtControl*")
            return self.answer(204)
        self.answer(200, panels["effects"]["select"] if path == "effects/select" else panels) if path in ("", "effects/select") \
            else self.answer(404)


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, *_):
        if args.all:
            say(self.RequestHandlerClass.who, "a connection ended without a question")


def serve(handler, port, tls=None):
    server = Server((args.address, port), handler)
    if tls:
        server.socket = tls.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    say(handler.who, f"answers on {'https' if tls else 'http'} port {port}")


def certificate():
    folder = tempfile.mkdtemp(prefix="lightswitch-sim-")
    key, cert = os.path.join(folder, "key.pem"), os.path.join(folder, "cert.pem")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes", "-days", "30",
                    "-subj", f"/C=NL/O=Simulated/CN={BRIDGE}", "-keyout", key, "-out", cert], check=True, capture_output=True,
                   env={**os.environ, "MSYS2_ARG_CONV_EXCL": "*"})
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)
    os.remove(key)
    os.remove(cert)
    os.rmdir(folder)
    return context


def colors(data):
    shown = [data[i:i + 3].hex() for i in range(0, len(data) - 2, 3)]
    return " ".join(shown[:4]) + (f" .. {shown[-1]} ({len(shown)})" if len(shown) > 4 else "")


def listen(who, port, take):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((args.address, port))

    def run():
        said = 0.0
        while True:
            try:
                data, sender = s.recvfrom(65536)
            except OSError:
                continue
            if silent():
                continue
            # (colors come many times a second: one line a second is printed)
            quiet = time.time() - said < 1
            if take(data, sender, quiet) and not quiet:
                said = time.time()

    threading.Thread(target=run, daemon=True).start()
    say(who, f"listens on UDP port {port}")


def wled_colors(data, _, quiet):
    global wled_live_until
    if len(data) >= 4 and data[0] == 4:
        wled_live_until = time.time() + data[1]
        if not quiet:
            say("WLED", f"from LED {data[2] << 8 | data[3]}, for {data[1]} s: {colors(data[4:])}")
        return True
    if data[:2] == bytes([2, 0]):
        wled_live_until = 0
        say("WLED", "released: its own effect again")
    return False


def nanoleaf_colors(data, _, quiet):
    count = struct.unpack(">H", data[:2])[0] if len(data) >= 2 else 0
    if len(data) != 2 + count * 8:
        say("Nanoleaf", f"not a frame: {len(data)} bytes for {count} panels")
        return False
    if not quiet:
        say("Nanoleaf", " ".join(f"{struct.unpack('>H', data[i:i + 2])[0]}={data[i + 2:i + 5].hex()}" for i in range(2, len(data), 8)))
    return True


def govee_message(data, sender, _):
    try:
        message = json.loads(data)["msg"]
        command, change = message["cmd"], message["data"]
    except (ValueError, KeyError, TypeError):
        say("Govee", "not a message")
        return False
    reply = None
    if command == "scan":
        reply = {"ip": args.address, "device": "AA:BB:00:00:00:00:00:01", "sku": "H6000", "bleVersionHard": "3.01.01"}
    elif command == "devStatus":
        reply = govee
    elif command == "turn":
        govee["onOff"] = change["value"]
    elif command == "brightness":
        govee["brightness"] = change["value"]
    elif command == "colorwc":
        govee.update(change)
    if reply is None:
        say("Govee", f"{command} {json.dumps(change)}")
    else:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.bind((args.address, 0))
            s.sendto(json.dumps({"msg": {"cmd": command, "data": reply}}).encode(), (sender[0], args.govee_answer_port))
    return False


if args.only in (None, "wled"):
    serve(Wled, args.wled_port)
    listen("WLED", args.wled_udp_port, wled_colors)
if args.only in (None, "hue"):
    try:
        serve(Hue, args.hue_port, certificate())
    except FileNotFoundError:
        sys.exit("The Hue bridge needs openssl.exe on PATH; the others work with --only.")
if args.only in (None, "nanoleaf"):
    serve(Nanoleaf, args.nanoleaf_port)
    listen("Nanoleaf", args.nanoleaf_udp_port, nanoleaf_colors)
if args.only in (None, "govee"):
    listen("Govee", args.govee_scan_port, govee_message)
    listen("Govee", args.govee_control_port, govee_message)
try:
    while True:
        time.sleep(1)
except KeyboardInterrupt:
    pass
