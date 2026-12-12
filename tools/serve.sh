#!/usr/bin/env bash
# Serve build-web/ (or the dir given as $1) with correct wasm MIME, Range support (for lazy CD fetches),
# no-cache, and COOP/COEP headers (cross-origin isolation: needed for SharedArrayBuffer/pthreads).
# Usage: tools/serve.sh [dir] [port]     default: build-web 8080
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DIR="${1:-$ROOT/build-web}"
PORT="${2:-8080}"
exec python3 - "$DIR" "$PORT" <<'PY'
import sys, os, re
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
root, port = sys.argv[1], int(sys.argv[2])
os.chdir(root)

class H(SimpleHTTPRequestHandler):
    extensions_map = {**SimpleHTTPRequestHandler.extensions_map,
                      '.wasm': 'application/wasm', '.js': 'text/javascript',
                      '.mjs': 'text/javascript', '.data': 'application/octet-stream',
                      '.bin': 'application/octet-stream'}
    def end_headers(self):
        self.send_header('Cross-Origin-Opener-Policy', 'same-origin')
        self.send_header('Cross-Origin-Embedder-Policy', 'require-corp')
        self.send_header('Cross-Origin-Resource-Policy', 'same-origin')
        self.send_header('Cache-Control', 'no-cache')
        self.send_header('Accept-Ranges', 'bytes')
        super().end_headers()
    def send_head(self):
        rng = self.headers.get('Range')
        path = self.translate_path(self.path)
        m = re.match(r'bytes=(\d*)-(\d*)$', rng or '')
        if not (m and os.path.isfile(path)):
            return super().send_head()
        size = os.path.getsize(path)
        a, b = m.groups()
        if a == '':
            start, end = max(0, size - int(b)), size - 1
        else:
            start, end = int(a), int(b) if b else size - 1
        end = min(end, size - 1)
        if start > end:
            self.send_error(416); return None
        f = open(path, 'rb'); f.seek(start)
        self.send_response(206)
        self.send_header('Content-Type', self.guess_type(path))
        self.send_header('Content-Range', f'bytes {start}-{end}/{size}')
        self.send_header('Content-Length', str(end - start + 1))
        self.end_headers()
        self._left = end - start + 1
        return f
    def copyfile(self, src, dst):
        left = getattr(self, '_left', None)
        self._left = None
        if left is None:
            return super().copyfile(src, dst)
        while left > 0:
            chunk = src.read(min(1 << 20, left))
            if not chunk: break
            dst.write(chunk); left -= len(chunk)

print(f'serving {root} on http://localhost:{port}/  (COOP/COEP on)')
ThreadingHTTPServer(('0.0.0.0', port), H).serve_forever()
PY
