"""A copy of the hub's tools/hub_login.py, kept the same, as this repository's hub submodule may be one from before it.

The hub's web login for the tools and tests: HTTP Digest (RFC 7616, MD5, qop=auth), as browsers speak it by
themselves, so the password never crosses the network. The hub refuses Basic on its web port. A hub from before
Digest offers Basic, the only login it takes, so one is updated, or checked by an older release's tools, as before.

A login keeps the hub's last nonce and counts its requests (nc), as the hub refuses a count it has had. A 401 with a
Digest challenge, as at first, after a restart or once a nonce is stale, gives a new nonce: take() it and send again.
"""
import base64
import hashlib
import http.client
import os
import re
import threading


def hub_password(secrets):
    """The hub password: HUB_PASSWORD, or else the web password in the hub's include/secrets.h at secrets, or the setup
    one a hub starts with. Raises ValueError saying what is missing."""
    if os.environ.get('HUB_PASSWORD'):
        return os.environ['HUB_PASSWORD']
    try:
        text = open(secrets, encoding='utf-8').read()
    except (OSError, TypeError):
        raise ValueError(f'no HUB_PASSWORD, and no secrets.h to read it from ({secrets})')
    for name in ('WEB_PASSWORD', 'SETUP_AP_PASSWORD'):
        m = re.search(r'^\s*#define\s+' + name + r'\s+"([^"]*)"', text, re.M)
        if m and m.group(1):
            return m.group(1)
    raise ValueError(f'no password in HUB_PASSWORD or {secrets}')


def _md5(text):
    return hashlib.md5(text.encode()).hexdigest()


class DigestLogin:
    def __init__(self, user, password):
        self.user, self.password = user, password
        self.realm = self.nonce = None
        self.nc = 0
        self.basic = False  # the hub offered Basic: one from before Digest
        self.digest_seen = False  # once it has offered Digest, Basic is never sent: that would be something posing as it
        self.lock = threading.Lock()

    def take(self, www_authenticate):
        """A 401's WWW-Authenticate header: True when it gave a Digest challenge, now used for the next requests."""
        text = www_authenticate or ''
        if text.startswith('Basic'):
            if self.digest_seen:
                return False
            with self.lock:
                self.basic, self.nonce = True, None
            return True
        if not text.startswith('Digest'):
            return False
        params = {k: quoted or bare for k, quoted, bare in re.findall(r'(\w+)=(?:"([^"]*)"|([^,\s]*))', text)}
        if 'nonce' not in params:
            return False
        with self.lock:
            self.realm, self.nonce, self.nc, self.basic = params.get('realm', ''), params['nonce'], 0, False
            self.digest_seen = True
        return True

    def ready(self):
        """Whether it can log in without asking the hub first: it has a nonce, or the hub takes Basic."""
        return self.basic or self.nonce is not None

    def header(self, method, uri):
        """The Authorization header for this request, or None before a challenge has given a nonce."""
        if self.basic:
            return 'Basic ' + base64.b64encode(f'{self.user}:{self.password}'.encode()).decode()
        with self.lock:
            if not self.nonce:
                return None
            self.nc += 1
            nc, nonce, realm = f'{self.nc:08x}', self.nonce, self.realm
        cnonce = os.urandom(8).hex()
        ha1 = _md5(f'{self.user}:{realm}:{self.password}')
        ha2 = _md5(f'{method}:{uri}')
        response = _md5(f'{ha1}:{nonce}:{nc}:{cnonce}:auth:{ha2}')
        return (f'Digest username="{self.user}", realm="{realm}", nonce="{nonce}", uri="{uri}", algorithm=MD5, qop=auth, '
                f'nc={nc}, cnonce="{cnonce}", response="{response}"')

    def prime(self, host, port, timeout=10, source=None, path='/api/info'):
        """Takes a nonce from the hub, by a request it refuses for want of a login, before one whose body should not be
        sent twice, such as a firmware upload. True when it gave one."""
        c = http.client.HTTPConnection(host, port, timeout=timeout, source_address=(source, 0) if source else None)
        try:
            c.request('GET', path)
            r = c.getresponse()
            r.read()
            return r.status == 401 and self.take(r.getheader('WWW-Authenticate'))
        finally:
            c.close()


def send(host, port, method, path, login, body=None, headers=None, timeout=10, source=None, tries=3):
    """One request with the login, taking a new nonce and sending again when the hub gives one. Returns the response,
    read: (status, its headers, its body)."""
    if isinstance(body, str):
        body = body.encode()
    for attempt in range(tries):
        h = dict(headers or {})
        auth = login.header(method, path) if login else None
        if auth:
            h['Authorization'] = auth
        if body is not None:
            h['Content-Length'] = str(len(body))
        c = http.client.HTTPConnection(host, port, timeout=timeout, source_address=(source, 0) if source else None)
        try:
            c.request(method, path, body, h)
            r = c.getresponse()
            data = r.read()
        finally:
            c.close()
        if r.status == 401 and login and attempt + 1 < tries and login.take(r.getheader('WWW-Authenticate')):
            continue
        return r.status, r.headers, data
