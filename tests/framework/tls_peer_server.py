#!/usr/bin/env python3
"""Test-only TLS echo peer fallback for hosts whose `openssl` CLI is LibreSSL.

macOS ships LibreSSL as /usr/bin/openssl; its `s_server` lacks `-rev` (reverse echo),
does not accept `host:port` in `-accept`, and has no OpenSSL 3 TLS options. When
tests/framework/tls_peer.h detects LibreSSL it launches this script instead, with the
same bare-port / reverse-echo / optional client-certificate-verification contract used
by utest_net_tls. Uses only the Python standard library (`ssl`), which on modern macOS
is linked against a real OpenSSL/LibreSSL TLS stack.

CLI (driven by tls_peer.h):
  tls_peer_server.py --port N --cert FILE --key FILE [--alpn PROTO] [--tls12]
                     [--require-client-cert --ca-file FILE]
"""
import argparse
import socket
import ssl
import sys


def parse() -> argparse.Namespace:
    p = argparse.ArgumentParser()
    p.add_argument("--port", type=int, required=True)
    p.add_argument("--cert", required=True)
    p.add_argument("--key", required=True)
    p.add_argument("--alpn", default=None)
    p.add_argument("--tls12", action="store_true")
    p.add_argument("--require-client-cert", action="store_true")
    p.add_argument("--ca-file", default=None)
    return p.parse_args()


def reverse_lines(payload: bytes) -> bytes:
    """Match `openssl s_server -rev`: reverse each line, keep its line break."""
    out = bytearray()
    for line in payload.splitlines(keepends=True):
        if line.endswith(b"\n"):
            out += line[:-1][::-1] + b"\n"
        else:
            out += line[::-1]
    return bytes(out)


def main() -> int:
    args = parse()
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(args.cert, args.key)
    if args.tls12:
        try:
            ctx.minimum_version = ssl.TLSVersion.TLSv1_2
            ctx.maximum_version = ssl.TLSVersion.TLSv1_2
        except (AttributeError, ValueError):
            pass
    if args.alpn:
        ctx.set_alpn_protocols([args.alpn])
    if args.require_client_cert:
        ctx.verify_mode = ssl.CERT_REQUIRED
        if args.ca_file:
            ctx.load_verify_locations(cafile=args.ca_file)

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", args.port))
    srv.listen(16)
    print(f"listening on 127.0.0.1:{args.port}", flush=True)

    while True:
        conn, _ = srv.accept()
        try:
            with ctx.wrap_socket(conn, server_side=True) as tls:
                while True:
                    data = tls.recv(65536)
                    if not data:
                        break
                    tls.sendall(reverse_lines(data))
        except (ssl.SSLError, OSError) as exc:
            print(f"peer connection ended: {exc}", flush=True)
            try:
                conn.close()
            except OSError:
                pass


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(0)