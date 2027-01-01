#!/usr/bin/env python3

# Copyright 2026 Janada Sroor
# SPDX-License-Identifier: Apache-2.0

"""
VioSpice Share Server
Lightweight backend for sharing schematics via short URLs.

Usage:
    python share_server.py [--port 8765] [--persist db_path]

Endpoints:
    POST /api/share     - Upload schematic, returns shortcode
    GET  /api/share/<id> - Download schematic by shortcode
    DELETE /api/share/<id> - Delete schematic
"""

import argparse
import json
import os
import signal
import sys
import tempfile
import time
import uuid
from datetime import datetime, timedelta
from http.server import HTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, parse_qs
import threading

try:
    import nanoid
except ImportError:
    nanoid = None

STORAGE = {}
STORAGE_LOCK = threading.Lock()
EXPIRY_DAYS = 30
MAX_BODY_BYTES = 10 * 1024 * 1024  # 10 MiB


def generate_shortcode():
    """Generate a unique 6-character shortcode."""
    for _ in range(32):
        code = nanoid.generate(size=6) if nanoid else uuid.uuid4().hex[:6]
        if code not in STORAGE:
            return code
    return uuid.uuid4().hex[:12]


def cleanup_expired():
    """Remove expired entries periodically."""
    while True:
        time.sleep(3600)
        try:
            with STORAGE_LOCK:
                now = datetime.now()
                expired = []
                for code, data in list(STORAGE.items()):
                    expires_raw = data.get("expiresAt") if isinstance(data, dict) else None
                    if not expires_raw:
                        continue
                    try:
                        expires = datetime.fromisoformat(str(expires_raw))
                    except (ValueError, TypeError):
                        continue
                    if now > expires:
                        expired.append(code)
                for code in expired:
                    STORAGE.pop(code, None)
                if expired:
                    print(f"Cleaned up {len(expired)} expired shares")
        except Exception as e:
            print(f"Warning: cleanup_expired error: {e}", file=sys.stderr)


def persist_storage(path):
    """Atomically persist STORAGE to JSON file."""
    if not path:
        return
    try:
        parent = os.path.dirname(os.path.abspath(path))
        os.makedirs(parent, exist_ok=True)
        with STORAGE_LOCK:
            snapshot = json.dumps(STORAGE)
        fd, tmp_path = tempfile.mkstemp(prefix=".share_db_", suffix=".tmp", dir=parent)
        try:
            with os.fdopen(fd, "w", encoding="utf-8") as f:
                f.write(snapshot)
            os.replace(tmp_path, path)
        except Exception:
            if os.path.exists(tmp_path):
                os.unlink(tmp_path)
            raise
        print(f"Saved {len(STORAGE)} shares to {path}")
    except Exception as e:
        print(f"Warning: Could not save storage: {e}", file=sys.stderr)


class ShareRequestHandler(BaseHTTPRequestHandler):
    def log_message(self, format, *args):
        print(f"[{self.address_string()}] {format % args}")

    def send_json_response(self, status, data):
        body = json.dumps(data).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        parsed = urlparse(self.path)

        if parsed.path == "/api/share":
            with STORAGE_LOCK:
                codes = list(STORAGE.keys())
            self.send_json_response(200, {"count": len(codes), "shares": codes})
            return

        if parsed.path.startswith("/api/share/"):
            code = parsed.path.split("/")[-1]
            with STORAGE_LOCK:
                data = STORAGE.get(code)

            if not data:
                self.send_json_response(404, {"error": "Not found"})
                return

            payload = data.get("schematic", data)
            if isinstance(payload, str):
                self.send_json_response(200, {"shortcode": code, "schematic": payload, "title": data.get("title", ""), "description": data.get("description", ""), "createdAt": data.get("createdAt", ""), "expiresAt": data.get("expiresAt", "")})
            else:
                self.send_json_response(200, data)
            return

        self.send_json_response(404, {"error": "Not found"})

    def do_POST(self):
        parsed = urlparse(self.path)

        if parsed.path != "/api/share":
            self.send_json_response(404, {"error": "Not found"})
            return

        try:
            content_length = int(self.headers.get("Content-Length", 0))
        except (ValueError, TypeError):
            self.send_json_response(400, {"error": "Invalid Content-Length header"})
            return

        if content_length <= 0 or content_length > MAX_BODY_BYTES:
            status = 413 if content_length > MAX_BODY_BYTES else 400
            self.send_json_response(status, {"error": f"Content-Length must be between 1 and {MAX_BODY_BYTES} bytes"})
            return

        body = self.rfile.read(content_length)

        try:
            data = json.loads(body)
        except json.JSONDecodeError:
            self.send_json_response(400, {"error": "Invalid JSON"})
            return

        if not isinstance(data, dict):
            self.send_json_response(400, {"error": "JSON body must be an object"})
            return

        schematic = data.get("schematic", "")
        title = data.get("title", "")
        description = data.get("description", "")

        if not schematic:
            self.send_json_response(400, {"error": "No schematic data"})
            return

        expiresAt = (datetime.now() + timedelta(days=EXPIRY_DAYS)).isoformat()

        share_data = {
            "schematic": schematic,
            "title": title,
            "description": description,
            "createdAt": datetime.now().isoformat(),
            "expiresAt": expiresAt,
        }

        with STORAGE_LOCK:
            code = generate_shortcode()
            STORAGE[code] = share_data

        short_url = f"viospice://share/{code}"
        full_url = f"https://viospice.com/share/{code}"

        self.send_json_response(
            201,
            {
                "shortcode": code,
                "shortUrl": short_url,
                "fullUrl": full_url,
                "expiresAt": expiresAt,
            },
        )

    def do_DELETE(self):
        parsed = urlparse(self.path)

        if not parsed.path.startswith("/api/share/"):
            self.send_json_response(404, {"error": "Not found"})
            return

        code = parsed.path.split("/")[-1]

        with STORAGE_LOCK:
            if code in STORAGE:
                del STORAGE[code]
                self.send_json_response(200, {"deleted": True})
            else:
                self.send_json_response(404, {"error": "Not found"})


def main():
    global STORAGE
    parser = argparse.ArgumentParser(description="VioSpice Share Server")
    parser.add_argument("--host", type=str, default="127.0.0.1", help="Host interface to bind (default: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=8765, help="Port to listen on")
    parser.add_argument(
        "--persist", type=str, help="Path to persist storage (JSON file)"
    )
    args = parser.parse_args()

    if args.persist and os.path.exists(args.persist):
        try:
            with open(args.persist, "r", encoding="utf-8") as f:
                loaded = json.load(f)
                if isinstance(loaded, dict):
                    with STORAGE_LOCK:
                        STORAGE = loaded
                    print(f"Loaded {len(STORAGE)} shares from {args.persist}")
        except Exception as e:
            print(f"Warning: Could not load storage: {e}", file=sys.stderr)

    server = HTTPServer((args.host, args.port), ShareRequestHandler)
    print(f"VioSpice Share Server running on http://{args.host}:{args.port}")
    print("Endpoints:")
    print("  POST   /api/share         - Upload schematic")
    print("  GET    /api/share/<code>  - Download schematic")
    print("  DELETE /api/share/<code>  - Delete schematic")

    def handle_sigterm(signum, frame):
        raise KeyboardInterrupt()

    signal.signal(signal.SIGTERM, handle_sigterm)

    cleanup_thread = threading.Thread(target=cleanup_expired, daemon=True)
    cleanup_thread.start()

    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nShutting down...")
        persist_storage(args.persist)

    server.server_close()


if __name__ == "__main__":
    main()
