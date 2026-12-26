"""Real HTTPS/Basic/WebDAV transport on loopback with a throwaway Secret Service."""

import base64
import collections
import re
from urllib.parse import urlsplit

from loopback import Handler, run

credentials = b"fixture:only-in-temporary-keychain"
objects = {}
calls = collections.Counter()
faults = collections.Counter()
folder = r"/dav/zml-sync-v1-[a-f0-9]{32}/"
key = r"(?:b-[a-f0-9]{64}|r-[a-f0-9]{64}(?:-[a-f0-9]{64}){0,2}\.json)"


class Dav(Handler):
    def handle_method(self):
        if self.headers.get("Authorization") != "Basic " + base64.b64encode(credentials).decode():
            return self.send(401)
        if self.headers.get("Cookie") or urlsplit(self.path).query:
            return self.send(400)
        n = int(self.headers.get("Content-Length", "0"))
        if n > 4 * 1024 * 1024:
            return self.send(413)
        body = self.rfile.read(n)
        path = self.path
        method = self.command
        calls[method] += 1
        if method == "OPTIONS" and path == "/dav/":
            return self.send(204, Allow="GET, PUT, MKCOL, PROPFIND")
        if method == "MKCOL" and re.fullmatch(folder, path):
            if path in objects:
                return self.send(405)
            objects[path] = {}
            return self.send(201)
        if method == "PROPFIND":
            if path != "/dav/" and not re.fullmatch(folder, path):
                return self.send(400)
            if self.headers.get("Depth") != ("0" if path == "/dav/" else "1"):
                return self.send(400)
            if path not in objects and path != "/dav/":
                return self.send(404)
            rows = [(path, "<d:collection/>")]
            rows.extend((path + name, "") for name in objects.get(path, {}))
            xml = '<d:multistatus xmlns:d="DAV:">'
            for href, kind in rows:
                xml += (f"<d:response><d:href>{href}</d:href><d:propstat><d:prop>"
                        f"<d:resourcetype>{kind}</d:resourcetype></d:prop>"
                        "<d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>")
            return self.send(207, (xml + "</d:multistatus>").encode(), **{"Content-Type": "application/xml"})
        if not re.fullmatch(folder + key, path):
            return self.send(400)
        root, _, name = path.rpartition("/")
        files = objects.get(root + "/")
        if files is None:
            return self.send(404)
        if self.interrupted(name, faults):
            return
        if method == "GET" and name in files:
            return self.send(200, files[name])
        if method == "PUT":
            if self.headers.get("If-None-Match") != "*" or name in files:
                return self.send(412)
            if any(value in body for value in (credentials, b"secret-account-id", b"secret-log", b"lock-not-synced")):
                return self.send(400)
            files[name] = body
            return self.send(201)
        return self.send(404)

    do_OPTIONS = do_PROPFIND = do_MKCOL = do_GET = do_PUT = handle_method


if __name__ == "__main__":
    run(Dav, "WEBDAV", "/dav/")
    assert all(calls[method] for method in ("OPTIONS", "PROPFIND", "GET", "PUT", "MKCOL"))
    assert faults["GET"] and faults["PUT"] and faults["pause"]
    print("Loopback WebDAV requests", dict(calls), "interrupted", dict(faults))
