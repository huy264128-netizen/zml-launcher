"""Loopback SigV4 interoperability fixture. Never uses any SDK, real accounts or external endpoints."""

import collections
import hashlib
import hmac
import re
from urllib.parse import parse_qsl, quote, urlsplit
from xml.sax.saxutils import escape

from loopback import Handler, run

objects = {}
calls = collections.Counter()
faults = collections.Counter()
probes = collections.Counter()
prefix_format = r"zml-sync-v1-[a-f0-9]{32}/"
object_format = r"(?:(?:b|check)-[a-f0-9]{64}|r-[a-f0-9]{64}(?:-[a-f0-9]{64}){0,2}\.json)"


def sha256(data):
    return hashlib.sha256(data).hexdigest()


class Bucket(Handler):
    def signed(self, url, body):
        params = parse_qsl(url.query, strict_parsing=True)
        query = "&".join(f"{quote(k, safe='')}={quote(v, safe='')}" for k, v in sorted(params))
        stamp = self.headers.get("x-amz-date", "")
        if url.query != query or not re.fullmatch(r"\d{8}T\d{6}Z", stamp):
            return False
        if sha256(body) != self.headers.get("x-amz-content-sha256") or self.headers.get("Cookie"):
            return False
        names = ["host", "x-amz-content-sha256", "x-amz-date"]
        if self.command == "PUT":
            if self.headers.get("If-None-Match") != "*":
                return False
            names.insert(1, "if-none-match")
        signed_headers = ";".join(names)
        headers = "".join(f"{name}:{self.headers[name]}\n" for name in names)
        request = "\n".join([self.command, url.path, query, headers, signed_headers, sha256(body)])
        scope = [stamp[:8], "us-east-1", "s3", "aws4_request"]
        key = b"AWS4only-in-temporary-keychain"
        for segment in scope:
            key = hmac.digest(key, segment.encode(), "sha256")
        auth = "\n".join(["AWS4-HMAC-SHA256", stamp, "/".join(scope), sha256(request.encode())])
        signature = hmac.digest(key, auth.encode(), "sha256").hex()
        expected = (f"AWS4-HMAC-SHA256 Credential=TESTONLY/{'/'.join(scope)}, "
                    f"SignedHeaders={signed_headers}, Signature={signature}")
        return hmac.compare_digest(self.headers.get("Authorization", ""), expected)

    def page(self, query):
        if query == "list-type=2&max-keys=1":
            calls["account"] += 1
            return self.send(200, b"<ListBucketResult><Name>bucket</Name></ListBucketResult>")
        params = dict(parse_qsl(query))
        prefix = params.pop("prefix", "")
        token = params.pop("continuation-token", "")
        if not re.fullmatch(prefix_format, prefix) or params != {
                "encoding-type": "url", "list-type": "2", "max-keys": "1000"}:
            return self.send(400)
        if token and not re.fullmatch(r"\d+\+/=&", token):
            return self.send(400)
        calls["continue" if token else "list"] += 1
        offset = int(token[:-4]) if token else 0
        names = sorted(key for key in objects if key.startswith(prefix))
        rows = names[offset:offset + 2]
        more = len(names) > offset + len(rows)
        xml = ('<ListBucketResult xmlns="http://s3.amazonaws.com/doc/2006-03-01/">'
               f'<Name>bucket</Name><Prefix>{quote(prefix, safe="")}</Prefix><EncodingType>url</EncodingType>'
               f'<KeyCount>{len(rows)}</KeyCount><IsTruncated>{str(more).lower()}</IsTruncated>')
        if more:
            cursor = escape(f"{offset + 2}+/=&")
            xml += f"<NextContinuationToken>{cursor}</NextContinuationToken>"
        for key in rows:
            xml += f"<Contents><Key>{quote(key, safe='')}</Key></Contents>"
        return self.send(200, (xml + "</ListBucketResult>").encode(), **{"Content-Type": "application/xml"})

    def handle_method(self):
        length = int(self.headers.get("Content-Length", 0))
        if not 0 <= length <= 4 * 1024 * 1024:
            return self.send(413)
        body = self.rfile.read(length)
        url = urlsplit(self.path)
        if not self.signed(url, body):
            return self.send(403)
        if self.command == "GET" and url.path == "/bucket":
            return self.page(url.query)
        if url.query or not re.fullmatch("/bucket/" + prefix_format + object_format, url.path):
            return self.send(400)
        key = url.path.removeprefix("/bucket/")
        folder, _, name = key.partition("/")
        calls[self.command] += 1
        if self.interrupted(name, faults):
            return
        if self.command == "GET":
            return self.send(200, objects[key]) if key in objects else self.send(404)
        if key in objects:
            return self.send(412)
        if name.startswith("check-"):
            if len(body) != 16 or name != "check-" + sha256(body):
                return self.send(400)
            probes[folder] += 1
        elif name.startswith("b-") and name != "b-" + sha256(body):
            return self.send(400)
        if any(value in body for value in (b"TESTONLY", b"only-in-temporary-keychain", b"secret-account-id",
                                           b"secret-log", b"lock-not-synced")):
            return self.send(400)
        objects[key] = body
        return self.send(200)

    do_GET = do_PUT = handle_method


if __name__ == "__main__":
    run(Bucket, "S3", "/bucket", "s3Permissions")
    assert all(calls[method] for method in ("account", "list", "continue", "GET", "PUT"))
    assert faults["GET"] and faults["PUT"] and faults["pause"]
    assert len(probes) == 10 and all(value == 1 for value in probes.values())
    print("Loopback S3 requests", dict(calls), "interrupted", dict(faults))
