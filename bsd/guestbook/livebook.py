#!/usr/bin/env python3
"""Public guestbook intake and private operator UI. Run behind the davepl.com edge."""
from contextlib import closing, contextmanager
import hashlib
import hmac
import html
import http.cookies
import json
import os
import re
import secrets
import socket
import sqlite3
import threading
import time
import urllib.parse
import urllib.request
from http.server import HTTPServer, BaseHTTPRequestHandler
from pathlib import Path

from guestbook import page, clean, classify, db, snapshot

STATE = Path(os.environ.get("GUESTBOOK_STATE", Path.home()/".local/state/pdp-guestbook"))
ORIGIN = os.environ.get("GUESTBOOK_ORIGIN","http://192.168.1.26:8097/")
PUBLISHER = os.environ.get("GUESTBOOK_PUBLISHER","192.168.1.26")
BIND = os.environ.get("GUESTBOOK_BIND","192.168.0.107")
EDGE = os.environ.get("GUESTBOOK_EDGE","192.168.1.45")
DOMAIN = "https://davepl.com"
PATH = "/guestbook/"
DATABASE = STATE/"queue.sqlite"
MAX = 64000
verified = (None, 0)


@contextmanager
def connect():
    with closing(db(DATABASE)) as con, con:
        yield con


def init():
    with connect() as con:
        cols = {r[1] for r in con.execute("pragma table_info(entries)")}
        if "visitor" not in cols:
            con.execute("alter table entries add column visitor text")
            con.execute("update entries set visitor='legacy-' || id")
        if "submitted" not in cols:
            con.execute("alter table entries add column submitted integer not null default 0")
        if "source" not in cols:
            con.execute("alter table entries add column source text")


def submit(visitor,name,message,source,now=None):
    now = int(time.time()) if now is None else now
    with connect() as con:
        con.execute("begin immediate")
        counts = con.execute("""select count(*),coalesce(sum(visitor=?),0),
            coalesce(sum(source IS ?),0) from entries where submitted>?""",
            (visitor,source,now-60)).fetchone()
        active = con.execute("select count(*) from entries where state IN ('queued','pending')").fetchone()[0]
        if counts[0] >= 12 or counts[1] >= 2 or counts[2] >= 4 or active >= 100:
            return False
        con.execute("""insert into entries(name,body,date,verdict,state,visitor,submitted,source)
                  values(?,?,date('now'),'QUEUED','queued',?,?,?)""",
                  (name,message,visitor,now,source))
    return True


def load_review_policy(path):
    if not path.exists():
        return "", ()
    cfg = json.loads(path.read_text())
    return cfg["prompt"], tuple(re.compile(p, re.IGNORECASE) for p in cfg["hold_patterns"])


def moderate(model_key, extra_policy="", hold_patterns=()):
    with connect() as con:
        row = con.execute("select id,name,body from entries where state='queued' order by id limit 1").fetchone()
    if not row:
        return False
    verdict = (classify(model_key,row[1],row[2], extra_policy)
               if extra_policy else classify(model_key,row[1],row[2]))
    text = row[1] + "\n" + row[2]
    if any(pattern.search(text) for pattern in hold_patterns):
        verdict = "OWNER REVIEW / " + verdict
    with connect() as con:
        con.execute("update entries set verdict=?,state=? where id=? and state='queued'",
                    (verdict,"approved" if verdict == "PASS / NOT USED" else "pending",row[0]))
    return True


def review(id_, decision):
    with connect() as con:
        con.execute("begin immediate")
        row = con.execute("select visitor,state from entries where id=?",(id_,)).fetchone()
        if not row:
            return
        if decision == "approve" and row[1] == "pending":
            con.execute("update entries set state='approved' where id=?", (id_,))
        elif decision == "delete":
            con.execute("update entries set state='rejected',body='',name='' where id=?",(id_,))
        elif decision == "delete_visitor":
            con.execute("update entries set state='rejected',body='',name='' where visitor=?",(row[0],))


def desired():
    with connect() as con:
        return snapshot(con)


def read_origin():
    with urllib.request.urlopen(ORIGIN,timeout=4) as r:
        return r.read(MAX+1)


def push_data(key,data):
    if not 0<len(data)<=MAX:
        raise ValueError("invalid snapshot size")
    with socket.create_connection((PUBLISHER,8098),timeout=5) as s:
        s.sendall(key.encode()+b"\n"+str(len(data)).encode()+b"\n"+data)
        with s.makefile("rb") as f:
            if f.readline(4) != b"OK\n":
                raise OSError("publisher did not acknowledge snapshot")


def worker(model_key,publish_key,policy):
    last = None
    global verified
    while True:
        try:
            content = desired()
            if content != last:
                push_data(publish_key,content)
                if read_origin() != content:
                    raise OSError("Minerva did not return the published snapshot")
                last = content
                verified = (content, time.monotonic())
            elif time.monotonic() - verified[1] > 5:
                actual = read_origin()
                if actual == content:
                    verified = (actual, time.monotonic())
                else:
                    last = None
        except (OSError, ValueError):
            pass  # On mismatch the public reader fails closed; retry below.
        try:
            waiting = moderate(model_key,*policy)
        except sqlite3.Error:
            waiting = False
        time.sleep(.25 if waiting else 1)


class UnixHTTP(HTTPServer):
    address_family = socket.AF_UNIX
    def server_bind(self):
        self.socket.bind(self.server_address)
        os.chmod(self.server_address,0o600)
        self.server_name,self.server_port = "localhost",0


class Handler(BaseHTTPRequestHandler):
    def log_message(self,*_):
        pass
    def setup(self):
        self.request.settimeout(5)
        super().setup()
    def send(self,status,body=b"",cookie=None,location=None):
        self.send_response(status)
        for k,v in {
            "Content-Type":"text/html; charset=utf-8",
            "Content-Length":str(len(body)),
            "Cache-Control":"private, no-store, max-age=0",
            "X-Content-Type-Options":"nosniff",
            "Referrer-Policy":"same-origin",
            "Content-Security-Policy":"default-src 'none'; style-src 'unsafe-inline'; img-src https://pdp1173.com; form-action 'self'; frame-ancestors 'none'; base-uri 'none'",
        }.items():
            self.send_header(k,v)
        if cookie:
            self.send_header("Set-Cookie","__Secure-guest="+cookie+"; Path=/guestbook/; Secure; HttpOnly; SameSite=Strict; Max-Age=31536000")
        if location:
            self.send_header("Location",location)
        self.end_headers()
        if body and self.command != "HEAD":
            self.wfile.write(body)

    def edge(self):
        k = self.headers.get("X-Guestbook-Edge","")
        return (self.server.private or self.client_address[0] == EDGE
                and hmac.compare_digest(k.encode(),self.server.edge_key.encode()))

    def visitor(self):
        try:
            c = http.cookies.SimpleCookie(self.headers.get("Cookie",""))
            r = c.get("__Secure-guest")
            if r and re.fullmatch("[a-f0-9]{48}",r.value):
                return r.value
        except http.cookies.CookieError:
            pass
        return None

    def token(self,kind,ident=""):
        return hmac.new(self.server.tokens,(kind+":"+ident).encode(),hashlib.sha256).hexdigest()

    def fields(self):
        n=int(self.headers.get("Content-Length","0"))
        if not 0<n<=8192 or self.headers.get_content_type()!="application/x-www-form-urlencoded":
            raise ValueError()
        f=urllib.parse.parse_qs(self.rfile.read(n).decode("ascii"),max_num_fields=5,strict_parsing=True)
        if any(len(v)!=1 for v in f.values()):
            raise ValueError()
        return {k:v[0] for k,v in f.items()}

    def do_HEAD(self):
        if self.path.split("?",1)[0] not in (PATH,PATH+"book"):
            return self.send(404)
        self.do_GET()

    def do_GET(self):
        if not self.edge():
            return self.send(403)
        if self.server.private:
            return self.admin() if self.path == "/" else self.send(404)
        if self.path == "/guestbook":
            return self.send(301,location=PATH)
        if self.path == PATH+"book":
            try:
                raw,timestamp=verified
                if raw is None or time.monotonic()-timestamp > 20 or raw != desired():
                    raise OSError("Waiting for latest Minerva snapshot")
                return self.send(200,raw)
            except (OSError, ValueError):
                return self.send(503,page("Guestbook updating","<p>Refresh in a moment.</p>"))
        if self.path not in (PATH,PATH+"?submitted"):
            return self.send(404)
        old=self.visitor()
        visitor=old or secrets.token_hex(24)
        note="<p>Received. Approved posts appear in the book automatically. Others wait for review.</p>" if self.path.endswith("?submitted") else ""
        form=('<p><a href="/guestbook/book">Read the book on Minerva</a></p>'+note+
           '<p>Leave a short note about vintage computing. No links or private information.</p>'
           '<form method="post" action="/guestbook/submit">'
           '<input type="hidden" name="token" value="%s">'
           '<p><label>Display name <input name="name" required maxlength="48"></label></p>'
           '<label>Message <textarea name="body" required maxlength="500"></textarea></label>'
           '<button>Sign the guestbook</button></form>' % self.token("visitor",visitor))
        self.send(200,page("Dave’s Garage Guestbook",form,sponsor=True),None if old else visitor)

    def admin(self):
        token='<input type="hidden" name="token" value="%s">' % self.token("admin")
        body='<p>Pending posts appear first. Visitor deletion uses this browser’s visitor ID, not the display name.</p>'
        with connect() as con:
            rows=con.execute("""select id,name,body,verdict,state from entries where state != 'rejected'
                order by case state when 'pending' then 0 when 'queued' then 1 else 2 end,id desc""")
            for id_,name,text,verdict,state in rows:
                body+=('<article><b>%s</b> · %s · %s<pre>%s</pre>' %
                       tuple(map(html.escape,(name,state,verdict,text))))
                body+='<form method="post" action="/review">'+token+'<input name="id" type="hidden" value="%d">' % id_
                if state=="pending":
                    body+='<button name="decision" value="approve">Approve</button> '
                body+='<button name="decision" value="delete">Delete post</button> '
                body+='<button formaction="/confirm-visitor" name="decision" value="delete_visitor">Delete all by this visitor…</button></form></article>'
        self.send(200,page("Guestbook moderation",body))

    def do_POST(self):
        if not self.edge():
            return self.send(403)
        try:
            v=self.fields()
            proof=v.get("token","").encode()
            if self.server.private and self.path in ("/review","/confirm-visitor"):
                if not hmac.compare_digest(proof,self.token("admin").encode()):
                    return self.send(403)
                id_=int(v["id"])
                if self.path=="/confirm-visitor":
                    form=('<p>Delete every existing post from the same visitor ID? Display names are not used.</p>'
                          '<form action="/review" method="post">'
                          '<input type="hidden" name="token" value="%s"><input type="hidden" name="id" value="%d">'
                          '<button name="decision" value="delete_visitor">Yes, delete all</button> <a href="/">Cancel</a></form>'
                          % (self.token("admin"),id_))
                    return self.send(200,page("Confirm visitor deletion",form))
                if v.get("decision") not in ("approve","delete","delete_visitor"):
                    return self.send(400)
                review(id_,v["decision"])
                return self.send(303,location="/")
            if not self.server.private and self.path == PATH+"submit":
                visitor=self.visitor()
                if (self.headers.get("Origin") != DOMAIN or not visitor
                    or not hmac.compare_digest(proof,self.token("visitor",visitor).encode())):
                    return self.send(403,page("Please reload the guestbook",
                        '<p>Open a fresh <a href="/guestbook/">guestbook form</a> and try again. '
                        'Your browser must allow site cookies.</p>'))
                name,body=clean(v["name"],v["body"])
                # The proxy overwrites the soft client rate-limit key.
                # Per-browser and global limits still apply if a client address cannot be relied on.
                ip=self.headers.get("X-Guestbook-Client","")[:80]
                source=hmac.new(self.server.tokens,ip.encode(),hashlib.sha256).hexdigest()
                if not submit(visitor,name,body,source):
                    return self.send(429,page("Guestbook busy","<p>Try again later.</p>"))
                return self.send(303,location=PATH+"?submitted")
        except (ValueError,KeyError,UnicodeError,TimeoutError):
            return self.send(400,page("Post not accepted","<p>Use a short plain-text message without links.</p>"))
        self.send(404)


def main():
    os.umask(0o077)
    STATE.mkdir(mode=0o700,parents=True,exist_ok=True)
    init()
    token=secrets.token_bytes(32)
    edge=(STATE/"edge.key").read_text().strip()
    publisher=(STATE/"publish.key").read_text().strip()
    model=(Path.home()/".config/llama-coding/api-key").read_text().splitlines()[0].strip()
    policy=load_review_policy(STATE/"review-policy.json")
    addr=STATE/"live-admin.sock"
    if addr.exists():
        s=socket.socket(socket.AF_UNIX)
        try:
            s.connect(str(addr))
        except ConnectionRefusedError:
            addr.unlink()
        else:
            raise SystemExit("admin socket already running")
        finally:
            s.close()
    with UnixHTTP(str(addr),Handler) as admin,HTTPServer((BIND,8791),Handler) as public:
        for s in (admin,public):
            s.private=s is admin
            s.tokens,s.edge_key=token,edge
        threading.Thread(target=admin.serve_forever,daemon=True).start()
        threading.Thread(target=worker,args=(model,publisher,policy),daemon=True).start()
        public.serve_forever()


if __name__=="__main__":
    main()
