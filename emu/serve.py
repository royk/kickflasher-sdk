"""Serve the emulator page to this computer only, and open it in the browser."""

import argparse
import functools
import http.server
import pathlib
import sys
import webbrowser


class Handler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        # A reload must get the firmware just built, not a cached one.
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_request(self, code="-", size="-"):
        pass  # errors are still logged


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--port", type=int, default=8777)
parser.add_argument("--no-open", action="store_true", help="do not open the browser")
args = parser.parse_args()

root = pathlib.Path(__file__).resolve().parent.parent
try:
    server = http.server.ThreadingHTTPServer(
        ("127.0.0.1", args.port), functools.partial(Handler, directory=root))
except OSError as error:
    sys.exit(f"cannot use port {args.port}: {error.strerror}. Try: make run PORT={args.port + 1}")
url = f"http://127.0.0.1:{args.port}/emu/web/"
print(f"Emulator at {url} (Ctrl-C stops it)", flush=True)
if not args.no_open:
    webbrowser.open(url)
try:
    server.serve_forever()
except KeyboardInterrupt:
    print()
