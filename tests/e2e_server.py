"""Fake GitHub release API for e2e_update.ps1 and e2e_repack.ps1 (localhost only).
usage: e2e_server.py <port> <dir with zip+checksums.txt> <zip name>
A half-life-repack-stub-*.exe in the dir is listed as an extra asset (repack stub)."""
import http.server, json, os, sys

port, root, zipname = int(sys.argv[1]), sys.argv[2], sys.argv[3]
base = "http://127.0.0.1:%d" % port

class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        if self.path == "/repos/patatties/half-life-online/releases/latest":
            assets = [{"name": "checksums.txt", "browser_download_url": base + "/dl/checksums.txt"},
                      {"name": zipname, "browser_download_url": base + "/dl/" + zipname}]
            for n in sorted(os.listdir(root)):
                if n.startswith("half-life-repack-stub-") and n.endswith(".exe"):
                    assets.append({"name": n, "browser_download_url": base + "/dl/" + n})
            body = json.dumps({"tag_name": "v9.9.9", "assets": assets}).encode()
        elif self.path.startswith("/dl/"):
            p = os.path.join(root, os.path.basename(self.path))
            if not os.path.isfile(p):
                self.send_error(404); return
            body = open(p, "rb").read()
        else:
            self.send_error(404); return
        self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers()
        self.wfile.write(body)

http.server.HTTPServer(("127.0.0.1", port), H).serve_forever()
