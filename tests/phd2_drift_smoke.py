"""Exercise the desktop guiding controls against an isolated PHD2 event server."""
import json
import math
import os
from pathlib import Path
import socketserver
import subprocess
import sys
import tempfile
import threading
import time


class Server(socketserver.ThreadingTCPServer):
    daemon_threads = True

    def __init__(self):
        super().__init__(("127.0.0.1", 0), Client)
        self.clients = set()
        self.mutex = threading.RLock()
        self.start_time = None
        self.active = False
        self.settled = False
        self.lock_point = [100.25, 80.5]
        self.positions = []

    def event(self, name, **kwargs):
        for client in list(self.clients):
            try:
                client.send({"Event": name, **kwargs})
            except OSError:
                self.clients.discard(client)

    def tick(self):
        with self.mutex:
            if not self.active:
                return
            elapsed = time.monotonic() - self.start_time
            if elapsed < 0.4:
                return
            if not self.settled:
                self.event("SettleDone", Status=0)
                self.settled = True
            if 3.5 <= elapsed < 5:
                self.event("StarLost")
            else:
                self.event("GuideStep")

    def rpc(self, method, params):
        if method == "guide":
            self.active = True
            self.start_time = time.monotonic()
            self.event("StartGuiding")
            self.event("SettleBegin")
        elif method == "stop_capture":
            self.active = False
            self.event("GuidingStopped")
        elif method == "get_app_state":
            return "Guiding" if self.active else "Stopped"
        elif method == "get_exposure":
            return 200
        elif method == "get_camera_frame_size":
            return [320, 240]
        elif method == "get_lock_position":
            return self.lock_point
        elif method == "set_lock_position":
            x, y, exact = params
            assert self.active and exact is True
            self.positions.append((time.monotonic() - self.start_time, x, y))
            self.lock_point = [x, y]
            self.event("LockPositionSet", X=x, Y=y)
        else:
            raise ValueError(method)
        return 0


class Client(socketserver.StreamRequestHandler):
    def send(self, message):
        self.request.sendall(json.dumps(message).encode() + b'\r\n')

    def handle(self):
        server = self.server
        try:
            with server.mutex:
                server.clients.add(self)
                self.send({"Event": "AppState", "State": "Guiding" if server.active else "Stopped"})
            for line in self.rfile:
                message = json.loads(line)
                with server.mutex:
                    result = server.rpc(message["method"], message.get("params"))
                    self.send({"id": message["id"], "result": result})
        except (ConnectionError, OSError):
            pass
        finally:
            with server.mutex:
                server.clients.discard(self)


def main():
    exe = Path(sys.argv[1]).resolve(strict=True)
    with Server() as server, tempfile.TemporaryDirectory() as settings:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        env = dict(os.environ, PLANETCAPTURE_TEST_SETTINGS_DIRECTORY=settings,
                   QT_QPA_PLATFORM="offscreen", PLANETCAPTURE_SOFTWARE_ONLY="1",
                   PLANETCAPTURE_TEST_PHD2_PORT=str(server.server_address[1]))
        with subprocess.Popen([str(exe), "--guiding-smoke"], env=env) as app:
            deadline = time.monotonic() + 60
            while app.poll() is None and time.monotonic() < deadline:
                server.tick()
                time.sleep(.1)
            if app.poll() is None:
                app.kill()
            assert app.wait() == 0, "desktop guiding flow did not complete"
        server.shutdown()
        points = server.positions
        assert not server.active and len(points) >= 8, points
        assert all(abs(x - 100.25) <= 2.001 and math.isclose(y,80.5) for _,x,y in points), points
        assert min(x for _,x,_ in points) < 99.75 and max(x for _,x,_ in points) > 101.25, points
        assert not any(3.85 < t < 5.0 for t,_,_ in points), "drift during lost lock"
        print(f"{len(points)} confirmed PHD2 lock updates; bounded drift, reversal, loss and stop verified")


if __name__ == "__main__":
    main()
