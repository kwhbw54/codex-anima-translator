"""CACT's local OpenAI credential helper. The Qt app owns the UI and inference."""

import base64
from contextlib import contextmanager
from datetime import datetime
import hashlib
import hmac
from http.client import HTTPException
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from math import ceil
import os
from pathlib import Path
import re
import secrets
import subprocess
import sys
import tempfile
import time
from urllib.error import HTTPError, URLError
from urllib.parse import parse_qs, urlencode, urlsplit
from urllib.request import HTTPRedirectHandler, ProxyHandler, Request, build_opener
from uuid import uuid4

if os.name == "nt":
    import ctypes
    import msvcrt
    from ctypes import wintypes
else:
    import fcntl

ISSUER = "https://auth.openai.com"
RESOURCE = "https://api.openai.com/v1"
TOKEN_URL = ISSUER + "/api/accounts/oauth/token"
DYNAMIC_CLIENT = "dynamic_agent_client"
SCOPES = "openid profile email offline_access resource.invoke chatgpt.tokens.use.direct"
PLAN_SCOPES = {"offline_access", "resource.invoke", "chatgpt.tokens.use.direct"}
MAX_DOCUMENT = 256 * 1024
# The catalog can include full instructions and metadata for every listed model.
MAX_CATALOG = 4 * 1024 * 1024
MAX_VISIBLE_MODELS = 64
MODEL_SLUG = re.compile(r"[a-zA-Z0-9][a-zA-Z0-9_.-]{0,127}")
MAX_ERROR_BODY = 8192
SERVER_CODE = re.compile(r"[a-z0-9][a-z0-9_]{0,95}")
REQUEST_ID = re.compile(r"[a-zA-Z0-9_-]{1,128}")
WORKSPACE_SCOPE_DENIED = "3p_login_workspace_scope_denied"
CREDENTIAL_FIELDS = {
    "accesstoken", "refreshtoken", "idtoken", "idtokenhint", "token", "apikey", "clientsecret", "password",
    "authorization", "codeverifier", "codechallenge", "state", "nonce", "cookie", "setcookie", "authorizationcode",
    "sessiontoken", "credential", "encryptedauthmetadata", "perusersalt", "email", "sub", "subject",
    "clientid", "extagenthostid",
}
REFRESH_MARGIN = 60
LOGIN_TIMEOUT = 300


class ConnectionError(Exception):
    """A fixed error category safe to present without credentials or server bodies."""

    def __init__(self, reason, *, stage="", http_status=0, retry_at=0, diagnostic=None):
        super().__init__(reason)
        self.stage = stage
        self.http_status = http_status
        self.retry_at = retry_at
        self.diagnostic = diagnostic


@contextmanager
def connection_stage(stage):
    try:
        yield
    except ConnectionError as error:
        if not error.stage:
            error.stage = stage
        raise
    except (KeyError, OSError, TypeError, ValueError, RecursionError) as error:
        raise ConnectionError("invalid_response", stage=stage) from error


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def emit(**event):
    print(json.dumps(event, ensure_ascii=True), flush=True)


def windows_keyring(action, directory, kind, value):
    # DPAPI protects the whole credential record under the current Windows user.
    class DataBlob(ctypes.Structure):
        _fields_ = (("size", wintypes.DWORD), ("data", ctypes.c_void_p))

    path = directory / ("gemini-key.dpapi" if kind == "gemini-key" else "openai-" + kind + ".dpapi")
    try:
        if action == "clear":
            path.unlink(missing_ok=True)
            return b""
        if action == "lookup":
            try:
                with path.open("rb") as stream:
                    value = stream.read(MAX_DOCUMENT + 1)
            except FileNotFoundError:
                return b""
            if not value or len(value) > MAX_DOCUMENT:
                raise ConnectionError("keyring")

        system32 = 0x0800  # LOAD_LIBRARY_SEARCH_SYSTEM32
        crypt = ctypes.WinDLL("crypt32", use_last_error=True, winmode=system32)
        free = ctypes.WinDLL("kernel32", winmode=system32).LocalFree
        free.argtypes = (ctypes.c_void_p,)
        free.restype = ctypes.c_void_p
        convert = crypt.CryptProtectData if action == "store" else crypt.CryptUnprotectData
        convert.argtypes = (ctypes.POINTER(DataBlob), ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                            ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(DataBlob))
        convert.restype = wintypes.BOOL
        buffer = ctypes.create_string_buffer(value)
        encoded = DataBlob(len(value), ctypes.addressof(buffer))
        result = DataBlob()
        if not convert(ctypes.byref(encoded), None, None, None, None, 1, ctypes.byref(result)):
            raise ConnectionError("keyring")  # CRYPTPROTECT_UI_FORBIDDEN
        try:
            protected = ctypes.string_at(result.data, result.size)
        finally:
            free(result.data)
        if action == "lookup":
            return protected
        with tempfile.NamedTemporaryFile(mode="wb", dir=directory, delete=False) as temporary:
            staged = Path(temporary.name)
            try:
                temporary.write(protected)
                temporary.close()
                staged.replace(path)
            finally:
                temporary.close()
                staged.unlink(missing_ok=True)
        return b""
    except OSError as error:
        raise ConnectionError("keyring") from error


def keyring(action, directory, kind, value=None):
    if os.name == "nt":
        return windows_keyring(action, directory, kind, value)
    attributes = ["application", "CACT", "profile", str(directory), "credential", kind]
    name = {"key": "OpenAI API key", "gemini-key": "Gemini API key"}.get(kind, "ChatGPT account")
    label = ["--label=CACT " + name] if value else []
    environment = os.environ.copy()
    environment.pop("OPENAI_API_KEY", None)
    try:
        result = subprocess.run(
            ["/usr/bin/secret-tool", action, *label, *attributes], input=value or b"",
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=environment, timeout=30,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        raise ConnectionError("keyring") from error
    if result.returncode != 0:
        if action == "lookup":
            return b""
        raise ConnectionError("keyring")
    return result.stdout[:MAX_DOCUMENT].strip()


def valid_key(value, limit=16384):
    return isinstance(value, str) and 0 < len(value) <= limit and all(" " < ch <= "~" for ch in value)


def diagnostic_body(raw, secrets_to_redact):
    def redact(text):
        for secret in secrets_to_redact:
            if secret:
                text = text.replace(secret, "[redacted]")
        text = re.sub(r"(?i)\bBearer\s+[a-z0-9._~+/=-]+", "Bearer [redacted]", text)
        text = re.sub(r"\beyJ[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+(?:\.[A-Za-z0-9_-]+)+", "[redacted]", text)
        text = re.sub(r"\bsk-[A-Za-z0-9_-]+", "[redacted]", text)
        text = re.sub(r"(https?://[^\s?\"'<>]+)\?[^\s\"'<>]+", r"\1?[redacted]", text)
        return re.sub(r"[\w.+-]+@[\w.-]+\.[a-zA-Z]{2,}", "[redacted]", text)

    def scrub(value):
        if isinstance(value, dict):
            cleaned = {}
            for key, entry in value.items():
                field = re.sub(r"[^a-z0-9]", "", key.lower())
                sensitive_code = field == "code" and (not isinstance(entry, str) or not SERVER_CODE.fullmatch(entry))
                cleaned[redact(key)] = "[redacted]" if field in CREDENTIAL_FIELDS or sensitive_code else scrub(entry)
            return cleaned
        if isinstance(value, list):
            return [scrub(entry) for entry in value]
        return redact(value) if isinstance(value, str) else value

    truncated = len(raw) > MAX_ERROR_BODY
    text = raw[:MAX_ERROR_BODY].decode("utf-8", errors="replace")
    try:
        return scrub(json.loads(text)), truncated
    except (ValueError, RecursionError):
        # A broken JSON document can expose a partial credential field. Redact the rest of that line.
        text = re.sub(r"(?i)([\w-]*(?:token|secret|password|authorization|cookie|nonce|verifier|code|state)[\w-]*[\"']?\s*[:=])[^\r\n]+",
                      r"\1 [redacted]", text)
        return re.sub(r"[A-Za-z0-9_~+/=-]{48,}", "[redacted]", redact(text)), truncated


def read_json(url, *, fields=None, bearer=None, limit=MAX_DOCUMENT):
    headers = {"Accept": "application/json"}
    body = None
    if fields is not None:
        body = urlencode(fields).encode("ascii")
        headers["Content-Type"] = "application/x-www-form-urlencoded"
    if bearer is not None:
        headers["Authorization"] = "Bearer " + bearer
    request = Request(url, data=body, headers=headers)
    try:
        with build_opener(NoRedirect(), ProxyHandler({})).open(request, timeout=12) as response:
            data = response.read(limit + 1)
    except HTTPError as error:
        request_id = error.headers.get("x-request-id", "") if error.headers is not None else ""
        try:
            with error:
                raw = error.read(MAX_ERROR_BODY + 1)
        except (OSError, HTTPException):
            raw = b""
        secrets_to_redact = [value for key, value in (fields or {}).items()
                             if key in ("code", "code_verifier", "refresh_token", "client_id") and isinstance(value, str)]
        if bearer is not None:
            secrets_to_redact.append(bearer)
        payload, truncated = diagnostic_body(raw, secrets_to_redact)
        code = payload.get("error") if isinstance(payload, dict) else None
        if isinstance(code, dict):
            code = code.get("code")
        if isinstance(payload, dict):
            code = code or payload.get("error_code")
        diagnostic = {"response_body": payload, "body_truncated": truncated}
        if isinstance(code, str) and SERVER_CODE.fullmatch(code):
            diagnostic["error_code"] = code
        if isinstance(request_id, str) and REQUEST_ID.fullmatch(request_id):
            diagnostic["request_id"] = request_id
        if code == WORKSPACE_SCOPE_DENIED:
            reason = "workspace_access_denied"
        elif code == "invalid_client":
            reason = "invalid_client"
        elif code == "subscription_sharing_user_not_eligible":
            reason = "plan_ineligible"
        elif code in ("chatpass_v2_scope_not_authorized", "chatpass_v2_invalid_authorization_context"):
            reason = "plan_permission_missing"
        elif code in ("invalid_grant", "invalid_refresh_token", "token_expired", "refresh_token_expired",
                      "refresh_token_invalidated", "refresh_token_reused", "subscription_sharing_invalid_user") or (
                          bearer is not None and error.code == 401):
            reason = "sign_in_again"
        else:
            reason = "http_error"
        raise ConnectionError(reason, http_status=error.code, diagnostic=diagnostic) from error
    except (OSError, URLError, HTTPException, ValueError) as error:
        raise ConnectionError("network", diagnostic={"error_type": type(error).__name__}) from error
    if len(data) > limit:
        raise ConnectionError("response_too_large")
    try:
        result = json.loads(data)
    except (ValueError, RecursionError) as error:
        raise ConnectionError("invalid_response") from error
    if not isinstance(result, dict):
        raise ConnectionError("invalid_response")
    return result


def epoch():
    return int(time.time())


def host_id(directory):
    file = directory / "chatgpt-host-id"
    try:
        current = file.read_text(encoding="ascii").strip()
        if not current.startswith("urn:uuid:") or len(current) != 45:
            raise ConnectionError("local_settings")
        return current
    except FileNotFoundError:
        result = uuid4().urn
        with os.fdopen(os.open(file, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w", encoding="ascii") as handle:
            handle.write(result + "\n")
        return result


def verified_identity(value, client_id, nonce):
    try:
        import jwt
    except ImportError as error:
        raise ConnectionError("jwt_unavailable") from error
    if not valid_key(value):
        raise ConnectionError("invalid_identity")
    metadata = read_json(ISSUER + "/.well-known/openid-configuration")
    address = metadata.get("jwks_uri", "")
    parts = urlsplit(address if isinstance(address, str) else "")
    if (metadata.get("issuer") != ISSUER or parts.scheme != "https" or parts.netloc != "auth.openai.com"
            or not parts.path or parts.query or parts.fragment):
        raise ConnectionError("invalid_identity")
    jwks = read_json(address)
    try:
        header = jwt.get_unverified_header(value)
        algorithm = header.get("alg")
        key_id = header.get("kid")
        if not isinstance(key_id, str) or algorithm not in ("RS256", "ES256"):
            raise ConnectionError("invalid_identity")
        key = next(item for item in jwt.PyJWKSet.from_dict(jwks).keys
                   if item.key_id == key_id and item.algorithm_name == algorithm)
        claims = jwt.decode(value, key.key, algorithms=[algorithm], audience=client_id, issuer=ISSUER,
                            options={"require": ["exp", "iss", "aud", "sub", "nonce"]})
        if (not isinstance(claims["nonce"], str) or not hmac.compare_digest(claims["nonce"], nonce)
                or ("azp" in claims and claims["azp"] != client_id)
                or (isinstance(claims["aud"], list) and len(claims["aud"]) > 1 and claims.get("azp") != client_id)):
            raise ConnectionError("invalid_identity")
    except (jwt.PyJWTError, StopIteration, ValueError, TypeError) as error:
        raise ConnectionError("invalid_identity") from error
    return claims


def request_authorization_code(existing_client, identifier, *, request_plan_consent, retry, id_token_hint):
    state = secrets.token_urlsafe(32)
    nonce = secrets.token_urlsafe(32)
    verifier = secrets.token_urlsafe(48)
    challenge = base64.urlsafe_b64encode(hashlib.sha256(verifier.encode("ascii")).digest()).decode().rstrip("=")

    class Callback(BaseHTTPRequestHandler):
        def setup(self):
            self.request.settimeout(2)
            super().setup()

        def log_message(self, *_):
            pass

        def do_GET(self):
            try:
                path = urlsplit(self.path)
                query = parse_qs(path.query, keep_blank_values=True, max_num_fields=16)
                states = query.get("state", [])
                matched = (not path.netloc and self.headers.get("Host") == f"127.0.0.1:{self.server.server_port}"
                           and path.path == "/auth/callback" and len(states) == 1 and states[0].isascii()
                           and hmac.compare_digest(states[0], state))
            except ValueError:
                matched = False
            if not matched:
                self.reply(400, "This callback does not match the sign-in started by CACT.")
                return
            if "error" in query or "error_code" in query:
                fields = {name: query[name][0] for name in ("error", "error_code", "error_description", "error_reason", "request_id")
                          if len(query.get(name, [])) == 1}
                body, truncated = diagnostic_body(json.dumps(fields).encode("utf-8"),
                                                  (state, nonce, existing_client, id_token_hint))
                code = fields.get("error_code") or fields.get("error", "")
                if WORKSPACE_SCOPE_DENIED in (code, fields.get("error_reason")):
                    code = WORKSPACE_SCOPE_DENIED
                    reason = "workspace_access_denied"
                else:
                    reason = "sign_in_cancelled" if code == "access_denied" else "callback_error"
                diagnostic = {"response_body": body, "body_truncated": truncated}
                if SERVER_CODE.fullmatch(code):
                    diagnostic["error_code"] = code
                if REQUEST_ID.fullmatch(fields.get("request_id", "")):
                    diagnostic["request_id"] = fields["request_id"]
                completed.append(ConnectionError(reason, stage="callback", diagnostic=diagnostic))
                self.reply(200, "ChatGPT sign-in was not completed. You can close this tab.")
                return
            codes = query.get("code", [])
            clients = query.get("client_id", [existing_client] if existing_client else [])
            if (len(codes) != 1 or not valid_key(codes[0]) or len(clients) != 1
                    or not valid_key(clients[0], 256) or clients[0] == DYNAMIC_CLIENT
                    or (existing_client and clients[0] != existing_client)):
                self.reply(400, "CACT could not verify the sign-in callback.")
                completed.append(ConnectionError("invalid_response", stage="callback"))
                return
            completed.append((codes[0], clients[0]))
            self.reply(200, "Sign-in returned to CACT. You can close this tab.")

        def reply(self, status, message):
            self.send_response(status)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Referrer-Policy", "no-referrer")
            self.end_headers()
            self.wfile.write(message.encode("utf-8"))

    completed = []
    with HTTPServer(("127.0.0.1", 0), Callback) as listener:
        listener.timeout = 0.5
        redirect = f"http://127.0.0.1:{listener.server_port}/auth/callback"
        options = {
            "client_id": existing_client or DYNAMIC_CLIENT,
            "ext_agent_host_id": identifier, "response_type": "code", "redirect_uri": redirect,
            "scope": SCOPES, "resource": RESOURCE, "state": state, "nonce": nonce,
            "code_challenge_method": "S256", "code_challenge": challenge,
        }
        if not existing_client:
            options["agent_name_hint"] = "CACT"
        else:
            if id_token_hint:
                options["id_token_hint"] = id_token_hint
            if request_plan_consent:
                options["prompt"] = "consent"
        emit(browser=ISSUER + "/api/accounts/authorize?" + urlencode(options),
             registration="retry" if retry else ("saved" if existing_client else "new"))
        deadline = time.monotonic() + LOGIN_TIMEOUT
        while not completed and time.monotonic() < deadline:
            listener.handle_request()
    if not completed:
        raise ConnectionError("sign_in_timeout", stage="callback")
    if isinstance(completed[0], ConnectionError):
        raise completed[0]
    code, client_id = completed[0]
    emit(progress="callback_received")
    return client_id, nonce, {
        "grant_type": "authorization_code", "client_id": client_id, "code": code,
        "code_verifier": verifier, "redirect_uri": redirect, "resource": RESOURCE,
    }


def authorization(existing_client, identifier, *, request_plan_consent=False, id_token_hint=None):
    # A rejected code is single-use. Retain only the issued client for this pending
    # sign-in, never a registration on disk until identity validation succeeds.
    for attempt in (1, 2):
        client_id, nonce, fields = request_authorization_code(
            existing_client, identifier, request_plan_consent=request_plan_consent, retry=attempt == 2,
            id_token_hint=id_token_hint)
        try:
            with connection_stage("token_exchange"):
                tokens = read_json(TOKEN_URL, fields=fields)
            break
        except ConnectionError as error:
            error.diagnostic = {**(error.diagnostic or {}), "attempt": attempt}
            if (attempt != 1 or error.http_status != 400
                    or error.diagnostic.get("error_code") != "invalid_grant"):
                raise
            emit(progress="authorization_retry", error=str(error), stage=error.stage,
                 http_status=error.http_status, diagnostic=error.diagnostic)
            existing_client = client_id
            del fields
    with connection_stage("identity"):
        claims = verified_identity(tokens.get("id_token"), client_id, nonce)
    with connection_stage("token_exchange"):
        profile = {"client_id": client_id, "subject": claims["sub"],
                   "email": claims.get("email", ""), "id_token": tokens["id_token"], "scope": tokens.get("scope", "")}
        if not isinstance(profile["scope"], str):
            raise ConnectionError("invalid_response")
        # Keep the verified registration so the user can grant plan access later.
        return finalized(tokens, profile) if has_plan_permission(profile) else profile


def has_plan_permission(profile):
    scope = profile.get("scope", "")
    return isinstance(scope, str) and PLAN_SCOPES.issubset(scope.split())


def finalized(tokens, profile):
    scope = tokens.get("scope", profile.get("scope", ""))
    if not isinstance(scope, str):
        raise ConnectionError("invalid_response")
    if not PLAN_SCOPES.issubset(scope.split()):
        raise ConnectionError("plan_permission_missing")
    expires = tokens.get("expires_in")
    if (type(expires) is not int or not 1 <= expires <= 86400
            or not valid_key(tokens.get("access_token")) or not valid_key(tokens.get("refresh_token"))
            or str(tokens.get("token_type", "")).lower() != "bearer"):
        raise ConnectionError("invalid_response")
    expires_at = epoch() + expires
    earliest = tokens.get("earliest_refresh_at")
    if isinstance(earliest, str):
        try:
            parsed = datetime.fromisoformat(earliest)
            earliest = parsed.timestamp() if parsed.tzinfo is not None else expires_at
        except (ValueError, OSError, OverflowError):
            earliest = expires_at
    if earliest is None:
        earliest = 0
    if type(earliest) not in (int, float) or not 0 <= earliest <= 253402300799:
        earliest = expires_at
    return {**profile, "scope": scope, "access_token": tokens["access_token"],
            "refresh_token": tokens["refresh_token"], "expires_at": expires_at, "earliest_refresh_at": ceil(earliest)}


def refresh_time(profile):
    return max(profile.get("expires_at", 0) - REFRESH_MARGIN, profile.get("earliest_refresh_at", 0))


def list_models(token):
    catalog = read_json(RESOURCE + "/models", bearer=token, limit=MAX_CATALOG)
    choices = catalog.get("models")
    if not isinstance(choices, list):
        raise ConnectionError("invalid_response")
    models = []
    seen = set()
    for entry in choices:
        if not isinstance(entry, dict) or entry.get("visibility") != "list":
            continue
        slug = entry.get("slug")
        if not isinstance(slug, str) or not MODEL_SLUG.fullmatch(slug) or slug in seen:
            continue
        label = entry.get("display_name")
        if not isinstance(label, str) or not 1 <= len(label) <= 96 or not label.isprintable() or not label.strip():
            label = slug
        seen.add(slug)
        models.append({"slug": slug, "display_name": label})
        if len(models) == MAX_VISIBLE_MODELS:
            break
    if not models:
        raise ConnectionError("no_models")
    return models


def plan(directory, authenticate, credential="plan"):
    if not re.fullmatch(r"plan(?:-[0-9a-f]{32})?", credential):
        raise ConnectionError("invalid_response", stage="profile")
    raw = keyring("lookup", directory, credential)
    profile = json.loads(raw) if raw else {}
    if not isinstance(profile, dict):
        raise ConnectionError("invalid_response")
    if authenticate:
        hint = profile.get("id_token") if profile.get("client_id") and profile.get("subject") else None
        connected = authorization(profile.get("client_id"), host_id(directory),
                                  request_plan_consent="scope" in profile and not has_plan_permission(profile),
                                  id_token_hint=hint if valid_key(hint) else None)
        if profile and connected["subject"] != profile.get("subject"):
            raise ConnectionError("invalid_identity", stage="identity")
        profile = connected
        keyring("store", directory, credential, json.dumps(profile).encode("utf-8"))
        if credential != "plan":
            emit(progress="registration_saved")
    elif not profile:
        raise ConnectionError("no_key", stage="profile")
    if "scope" in profile and not has_plan_permission(profile):
        raise ConnectionError("plan_permission_missing", stage="permissions")
    if not authenticate and epoch() >= refresh_time(profile):
        with connection_stage("token_refresh"):
            if not valid_key(profile.get("refresh_token")):
                raise ConnectionError("sign_in_again")
            try:
                refreshed = read_json(TOKEN_URL, fields={
                    "grant_type": "refresh_token", "client_id": profile["client_id"],
                    "refresh_token": profile["refresh_token"], "resource": RESOURCE,
                })
            except ConnectionError as error:
                if str(error) == "sign_in_again":
                    registration = {key: profile[key] for key in ("client_id", "subject", "email") if key in profile}
                    keyring("store", directory, credential, json.dumps(registration).encode("utf-8"))
                raise
            try:
                profile = finalized(refreshed, profile)
            except ConnectionError as error:
                if str(error) == "plan_permission_missing":
                    identity = {key: profile[key] for key in ("client_id", "subject", "email", "id_token") if key in profile}
                    identity["scope"] = refreshed.get("scope", "")
                    keyring("store", directory, credential, json.dumps(identity).encode("utf-8"))
                raise
        # A successful refresh invalidates the old token. Save its replacement before listing models.
        keyring("store", directory, credential, json.dumps(profile).encode("utf-8"))
    elif profile.get("expires_at", 0) <= epoch():
        raise ConnectionError("refresh_wait", stage="token_refresh", retry_at=refresh_time(profile))
    if not has_plan_permission(profile) or not valid_key(profile.get("access_token")):
        raise ConnectionError("sign_in_again", stage="profile")
    with connection_stage("model_catalog"):
        models = list_models(profile["access_token"])
    emit(provider="chatgpt", token=profile["access_token"], models=models,
         email=profile.get("email", ""), expires_at=profile["expires_at"], refresh_at=refresh_time(profile))


def main():
    if len(sys.argv) not in (3, 4) or sys.argv[1] not in (
            "sign-in", "load-plan", "load-key", "save-key", "load-gemini-key", "save-gemini-key", "remove-gemini-key"):
        return 2
    action, path = sys.argv[1:3]
    if len(sys.argv) == 4 and action not in ("sign-in", "load-plan"):
        return 2
    directory = Path(path).resolve()
    try:
        directory.mkdir(mode=0o700, parents=True, exist_ok=True)
        with os.fdopen(os.open(directory / "openai-connection.lock", os.O_CREAT | os.O_RDWR, 0o600), "r+") as lock:
            if os.name == "nt":
                try:
                    msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
                except PermissionError as error:
                    raise ConnectionError("busy") from error
            else:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            if action in ("sign-in", "load-plan"):
                plan(directory, action == "sign-in", sys.argv[3] if len(sys.argv) == 4 else "plan")
            elif action == "remove-gemini-key":
                keyring("clear", directory, "gemini-key")
                emit(provider="gemini-removed")
            else:
                gemini = action in ("save-gemini-key", "load-gemini-key")
                kind = "gemini-key" if gemini else "key"
                if action.startswith("save-"):
                    key = sys.stdin.buffer.read(2049).decode("ascii")
                    if not valid_key(key, 2048):
                        raise ConnectionError("invalid_key")
                    keyring("store", directory, kind, key.encode("ascii"))
                else:
                    key = keyring("lookup", directory, kind).decode("ascii")
                    if not valid_key(key, 2048):
                        raise ConnectionError("no_key")
                emit(provider="gemini" if gemini else "api-key", token=key)
    except ConnectionError as error:
        details = {"diagnostic": error.diagnostic} if error.diagnostic else {}
        if error.retry_at:
            details["retry_at"] = error.retry_at
        emit(error=str(error), stage=error.stage, http_status=error.http_status, **details)
        return 1
    except BlockingIOError:
        emit(error="busy")
        return 1
    except (KeyError, OSError, TypeError, ValueError, RecursionError):
        emit(error="invalid_response", stage="profile")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
