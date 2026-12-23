from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from datetime import datetime, timezone
import base64
import hashlib
from io import BytesIO
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest import mock
from urllib.error import HTTPError
from urllib.parse import parse_qs, urlencode, urlsplit
from urllib.request import ProxyHandler, build_opener

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import openai_connection as connection


class OpenAiConnectionTest(unittest.TestCase):
    def test_gemini_key_never_uses_the_openai_slot(self):
        key = b"synthetic-gemini-key"
        with TemporaryDirectory() as profile, mock.patch.object(connection, "keyring") as vault, \
                mock.patch.object(connection, "emit") as emit, mock.patch.object(sys, "stdin") as stdin:
            directory = Path(profile).resolve()
            stdin.buffer = BytesIO(key)
            for action in ("save-gemini-key", "load-gemini-key", "remove-gemini-key"):
                vault.return_value = key if action == "load-gemini-key" else b""
                with mock.patch.object(sys, "argv", ["helper", action, profile]):
                    self.assertEqual(connection.main(), 0)
                if action == "remove-gemini-key":
                    emit.assert_called_with(provider="gemini-removed")
                else:
                    emit.assert_called_with(provider="gemini", token=key.decode())
            self.assertEqual(vault.call_args_list, [
                mock.call("store", directory, "gemini-key", key),
                mock.call("lookup", directory, "gemini-key"),
                mock.call("clear", directory, "gemini-key"),
            ])
            for file in directory.iterdir():
                self.assertNotIn(key, file.read_bytes())

    def test_authorization_checks_loopback_state_and_exchanges_code_with_pkce(self):
        options = {}
        client_id = "oaiapp_synthetic"
        host = "urn:uuid:07071dd1-431a-4802-ba20-0e4391d0a123"
        tokens = {"id_token": "synthetic-id", "access_token": "synthetic-access", "refresh_token": "synthetic-refresh",
                  "scope": connection.SCOPES, "token_type": "Bearer", "expires_in": 3600}

        def callback():
            redirect = options["redirect_uri"]
            fields = {"code": "synthetic-code", "state": options["state"], "client_id": client_id}
            opener = build_opener(ProxyHandler({}))
            with self.assertRaises(HTTPError) as rejected:
                opener.open(redirect + "?" + urlencode({**fields, "state": "wrong"}), timeout=2)
            self.assertEqual(rejected.exception.code, 400)
            rejected.exception.close()
            with opener.open(redirect + "?" + urlencode(fields), timeout=2) as accepted:
                self.assertEqual(accepted.status, 200)
                self.assertNotIn(b"synthetic-code", accepted.read())

        with ThreadPoolExecutor(max_workers=1) as worker:
            callbacks = []

            def emit_event(**event):
                if "browser" not in event:
                    return
                url = urlsplit(event["browser"])
                self.assertEqual((url.scheme, url.netloc, url.path), ("https", "auth.openai.com", "/api/accounts/authorize"))
                options.update({key: value[0] for key, value in parse_qs(url.query).items()})
                callbacks.append(worker.submit(callback))

            with ExitStack() as patches:
                patches.enter_context(mock.patch.object(connection, "LOGIN_TIMEOUT", 4))
                events = patches.enter_context(mock.patch.object(connection, "emit", side_effect=emit_event))
                exchange = patches.enter_context(mock.patch.object(connection, "read_json", return_value=tokens))
                verify = patches.enter_context(mock.patch.object(
                    connection, "verified_identity", return_value={"sub": "synthetic-subject"}))
                profile = connection.authorization(None, host)
                self.assertEqual(events.call_count, 2)
                self.assertEqual(events.call_args, mock.call(progress="callback_received"))
                callbacks[0].result()

        self.assertEqual(options["client_id"], "dynamic_agent_client")
        self.assertEqual(options["ext_agent_host_id"], host)
        self.assertEqual(options["resource"], connection.RESOURCE)
        self.assertEqual(options["code_challenge_method"], "S256")
        url, = exchange.call_args.args
        fields = exchange.call_args.kwargs["fields"]
        self.assertEqual(url, connection.TOKEN_URL)
        self.assertEqual(fields["redirect_uri"], options["redirect_uri"])
        self.assertEqual(fields["code"], "synthetic-code")
        self.assertEqual(fields["client_id"], client_id)
        digest = hashlib.sha256(fields["code_verifier"].encode("ascii")).digest()
        self.assertEqual(base64.urlsafe_b64encode(digest).decode("ascii").rstrip("="), options["code_challenge"])
        verify.assert_called_once_with("synthetic-id", client_id, options["nonce"])
        self.assertEqual(profile["subject"], "synthetic-subject")

    def test_invalid_grant_starts_a_fresh_browser_flow_with_the_issued_client(self):
        issued = "oaiapp_synthetic"
        host = "urn:uuid:07071dd1-431a-4802-ba20-0e4391d0a123"
        rejected = connection.ConnectionError("sign_in_again", http_status=400, diagnostic={
            "error_code": "invalid_grant", "response_body": {"error": "invalid_grant"}, "request_id": "req_first"})
        tokens = {"id_token": "synthetic-id", "scope": connection.SCOPES, "access_token": "synthetic-access",
                  "refresh_token": "synthetic-refresh", "token_type": "Bearer", "expires_in": 3600}
        requests, callbacks, events = [], [], []

        def callback(url):
            with build_opener(ProxyHandler({})).open(url, timeout=2) as response:
                self.assertEqual(response.status, 200)

        def handle(**event):
            if "browser" not in event:
                events.append(event)
                return
            params = {k: v[0] for k, v in parse_qs(urlsplit(event["browser"]).query).items()}
            requests.append(params)
            fields = {"code": f"synthetic-code-{len(requests)}", "state": params["state"]}
            if len(requests) == 1:
                self.assertEqual(event["registration"], "new")
                fields["client_id"] = issued
            else:
                self.assertEqual(event["registration"], "retry")
            callbacks.append(worker.submit(callback, params["redirect_uri"] + "?" + urlencode(fields)))

        with ThreadPoolExecutor(max_workers=1) as worker, ExitStack() as patches:
            patches.enter_context(mock.patch.object(connection, "LOGIN_TIMEOUT", 4))
            patches.enter_context(mock.patch.object(connection, "emit", side_effect=handle))
            exchange = patches.enter_context(mock.patch.object(connection, "read_json", side_effect=[rejected, tokens]))
            verify = patches.enter_context(mock.patch.object(
                connection, "verified_identity", return_value={"sub": "synthetic-subject"}))
            self.assertEqual(connection.authorization(None, host)["client_id"], issued)
            for task in callbacks:
                task.result()
        first, second = requests
        self.assertEqual(first["client_id"], connection.DYNAMIC_CLIENT)
        self.assertEqual(second["client_id"], issued)
        self.assertNotIn("agent_name_hint", second)
        self.assertEqual(first["ext_agent_host_id"], second["ext_agent_host_id"])
        for key in ("state", "nonce", "code_challenge"):
            self.assertNotEqual(first[key], second[key])
        self.assertEqual(exchange.call_count, 2)
        for i, options in enumerate(requests):
            fields = exchange.call_args_list[i].kwargs["fields"]
            self.assertEqual(fields["client_id"], issued)
            self.assertEqual(fields["redirect_uri"], options["redirect_uri"])
            self.assertEqual(fields["resource"], options["resource"])
            self.assertEqual(fields["code"], f"synthetic-code-{i + 1}")
            digest = hashlib.sha256(fields["code_verifier"].encode("ascii")).digest()
            self.assertEqual(base64.urlsafe_b64encode(digest).decode().rstrip("="), options["code_challenge"])
        verify.assert_called_once_with("synthetic-id", issued, second["nonce"])
        self.assertEqual([e["progress"] for e in events], ["callback_received", "authorization_retry", "callback_received"])
        self.assertEqual(events[1]["stage"], "token_exchange")
        self.assertEqual(events[1]["diagnostic"]["attempt"], 1)
        self.assertEqual(events[1]["diagnostic"]["request_id"], "req_first")
        self.assertNotIn("synthetic-code", json.dumps(events))

    def test_retry_is_bounded_and_only_for_rejected_authorization_codes(self):
        for status, code, attempts in [(400, "invalid_grant", 2), (400, "invalid_client", 1),
                                       (403, "subscription_sharing_user_not_eligible", 1), (500, "invalid_grant", 1)]:
            errors = [connection.ConnectionError("http_error", http_status=status,
                                                  diagnostic={"error_code": code}) for _ in range(attempts)]
            with self.subTest(status=status, code=code), ExitStack() as patches:
                authorize = patches.enter_context(mock.patch.object(
                    connection, "request_authorization_code", return_value=("issued", "nonce", {})))
                patches.enter_context(mock.patch.object(connection, "read_json", side_effect=errors))
                events = patches.enter_context(mock.patch.object(connection, "emit"))
                with self.assertRaises(connection.ConnectionError) as failed:
                    connection.authorization("issued", "host", request_plan_consent=True)
                self.assertEqual(authorize.call_count, attempts)
                self.assertEqual(events.call_count, attempts - 1)
                self.assertEqual(failed.exception.diagnostic["attempt"], attempts)
                self.assertEqual(failed.exception.stage, "token_exchange")
                authorize.assert_called_with("issued", "host", request_plan_consent=True, retry=attempts == 2,
                                             id_token_hint=None)

    def test_new_account_uses_separate_protected_record_and_keeps_verified_identity(self):
        directory = Path("/synthetic-profile")
        slot = "plan-" + "a" * 32
        profile = {"client_id": "issued", "subject": "synthetic-subject", "scope": "openid"}
        with ExitStack() as patches:
            keyring = patches.enter_context(mock.patch.object(connection, "keyring", return_value=b""))
            events = patches.enter_context(mock.patch.object(connection, "emit"))
            patches.enter_context(mock.patch.object(connection, "host_id", return_value="host"))
            authorize = patches.enter_context(mock.patch.object(connection, "authorization", return_value=profile))
            with self.assertRaisesRegex(connection.ConnectionError, "invalid_response"):
                connection.plan(directory, True, "../plan")
            keyring.assert_not_called()
            with self.assertRaisesRegex(connection.ConnectionError, "plan_permission_missing"):
                connection.plan(directory, True, slot)
            authorize.assert_called_once_with(None, "host", request_plan_consent=False, id_token_hint=None)
            self.assertEqual(keyring.call_args_list, [mock.call("lookup", directory, slot),
                                                     mock.call("store", directory, slot, json.dumps(profile).encode())])
            events.assert_called_once_with(progress="registration_saved")
            keyring.reset_mock()
            keyring.return_value = json.dumps(profile)
            authorize.return_value = {**profile, "subject": "unexpected"}
            with self.assertRaisesRegex(connection.ConnectionError, "invalid_identity"):
                connection.plan(directory, True, slot)
            keyring.assert_called_once_with("lookup", directory, slot)

    def test_renewal_saves_replacement_even_if_model_catalog_is_unavailable(self):
        profile = {"client_id": "oaiapp_synthetic", "access_token": "expired-access", "scope": connection.SCOPES,
                   "refresh_token": "old-refresh", "expires_at": 0}
        refreshed = {"access_token": "new-access", "refresh_token": "new-refresh", "token_type": "Bearer",
                     "expires_in": 3600}
        with mock.patch.object(connection, "keyring", side_effect=[json.dumps(profile), b""]) as keyring:
            with mock.patch.object(connection, "read_json", side_effect=[refreshed, connection.ConnectionError("network")]) as https:
                with self.assertRaisesRegex(connection.ConnectionError, "network"):
                    connection.plan(Path("/synthetic-profile"), False)
        self.assertEqual(https.call_args_list[0].kwargs["fields"]["refresh_token"], "old-refresh")
        self.assertEqual(https.call_args_list[1].kwargs["bearer"], "new-access")
        action, _, kind, stored = keyring.call_args.args
        self.assertEqual((action, kind), ("store", "plan"))
        self.assertEqual(json.loads(stored)["refresh_token"], "new-refresh")

    def test_keeps_a_valid_access_token_until_server_refresh_window(self):
        now = 1_800_000_000
        earliest = now + 3545
        for timestamp in (earliest, datetime.fromtimestamp(earliest, timezone.utc).isoformat()):
            with self.subTest(timestamp=timestamp):
                with mock.patch.object(connection, "epoch", return_value=now):
                    profile = connection.finalized({"access_token": "old-access", "refresh_token": "old-refresh",
                                                    "token_type": "Bearer", "expires_in": 3600,
                                                    "earliest_refresh_at": timestamp}, {"scope": connection.SCOPES})
                models = {"models": [{"slug": "gpt-6-luna", "visibility": "list"}]}
                with mock.patch.object(connection, "epoch", return_value=now + 3542), \
                        mock.patch.object(connection, "keyring", return_value=json.dumps(profile)), \
                        mock.patch.object(connection, "read_json", return_value=models) as https, \
                        mock.patch.object(connection, "emit") as emit:
                    connection.plan(Path("/synthetic-profile"), False)
                https.assert_called_once_with(connection.RESOURCE + "/models", bearer="old-access", limit=connection.MAX_CATALOG)
                self.assertEqual(emit.call_args.kwargs["refresh_at"], earliest)
                self.assertEqual(emit.call_args.kwargs["models"], [{"slug": "gpt-6-luna", "display_name": "gpt-6-luna"}])

    def test_expired_access_waits_without_requesting_models_before_the_refresh_window(self):
        profile = {"expires_at": 2000, "earliest_refresh_at": 2060, "access_token": "old-access"}
        with mock.patch.object(connection, "epoch", return_value=2001), \
                mock.patch.object(connection, "keyring", return_value=json.dumps(profile)), \
                mock.patch.object(connection, "read_json") as https:
            with self.assertRaisesRegex(connection.ConnectionError, "^refresh_wait$") as pending:
                connection.plan(Path("/synthetic-profile"), False)
        https.assert_not_called()
        self.assertEqual(pending.exception.retry_at, 2060)

    def test_rejected_refresh_clears_tokens_and_retains_registration(self):
        directory = Path("/synthetic-profile")
        identity = {"client_id": "oaiapp_synthetic", "subject": "synthetic-subject", "email": "sample@example.com"}
        expired = {**identity, "expires_at": 0, "access_token": "old-access", "refresh_token": "old-refresh",
                   "id_token": "old-id", "scope": connection.SCOPES}
        rejection = connection.ConnectionError("sign_in_again", http_status=400)
        with mock.patch.object(connection, "keyring", side_effect=[json.dumps(expired), b""]) as keyring, \
                mock.patch.object(connection, "read_json", side_effect=rejection) as https:
            with self.assertRaisesRegex(connection.ConnectionError, "^sign_in_again$") as failed:
                connection.plan(directory, False)
        self.assertEqual(failed.exception.stage, "token_refresh")
        self.assertEqual(failed.exception.http_status, 400)
        self.assertEqual(json.loads(keyring.call_args.args[3]), identity)
        https.assert_called_once()
        with mock.patch.object(connection, "keyring", return_value=json.dumps(identity)), \
                mock.patch.object(connection, "read_json") as https:
            with self.assertRaisesRegex(connection.ConnectionError, "^sign_in_again$"):
                connection.plan(directory, False)
        https.assert_not_called()

    def test_keeps_visible_catalog_in_provider_order_and_checks_plan_permission(self):
        models = {"models": [
            {"slug": "gpt-6-luna", "display_name": "GPT-6 Luna", "visibility": "list"},
            {"slug": "gpt-6.2-sol", "display_name": "GPT-6.2 Sol", "visibility": "list"},
            {"slug": "hidden", "display_name": "Hidden", "visibility": "hidden"},
            {"slug": "invalid model name", "display_name": "Invalid", "visibility": "list"},
            {"slug": "gpt-6-luna", "display_name": "Duplicate", "visibility": "list"},
        ]}
        with mock.patch.object(connection, "read_json", return_value=models):
            self.assertEqual(connection.list_models("synthetic-access"), [
                {"slug": "gpt-6-luna", "display_name": "GPT-6 Luna"},
                {"slug": "gpt-6.2-sol", "display_name": "GPT-6.2 Sol"},
            ])
        with self.assertRaisesRegex(connection.ConnectionError, "plan_permission_missing"):
            connection.finalized({"scope": "openid profile email"}, {})

    def test_model_catalog_can_exceed_the_token_response_limit(self):
        model = {"slug": "gpt-6.2-sol", "display_name": "GPT-6.2 Sol", "visibility": "list",
                 "base_instructions": "x" * (725 * 1024)}
        catalog = json.dumps({"models": [model]}).encode("utf-8")
        opener = mock.Mock()
        opener.open.side_effect = [BytesIO(catalog), BytesIO(catalog)]
        with mock.patch.object(connection, "build_opener", return_value=opener):
            self.assertEqual(connection.list_models("synthetic-access"), [{"slug": "gpt-6.2-sol", "display_name": "GPT-6.2 Sol"}])
            with self.assertRaisesRegex(connection.ConnectionError, "response_too_large"):
                connection.read_json(connection.TOKEN_URL, fields={"grant_type": "authorization_code"})

    def test_model_http_failure_preserves_the_stage_and_status(self):
        profile = {"access_token": "synthetic-access", "scope": connection.SCOPES,
                   "expires_at": connection.epoch() + 3600}
        opener = mock.Mock()
        opener.open.side_effect = HTTPError(connection.RESOURCE + "/models", 403, "Forbidden", {},
                                            BytesIO(b'{"detail":"synthetic private diagnostic"}'))
        with mock.patch.object(connection, "keyring", return_value=json.dumps(profile)):
            with mock.patch.object(connection, "build_opener", return_value=opener):
                with self.assertRaisesRegex(connection.ConnectionError, "^http_error$") as failed:
                    connection.plan(Path("/synthetic-profile"), False)
        self.assertEqual(failed.exception.stage, "model_catalog")
        self.assertEqual(failed.exception.http_status, 403)

    def test_token_error_body_preserves_provider_details_with_credentials_redacted(self):
        opener = mock.Mock()
        opener.open.side_effect = HTTPError(connection.TOKEN_URL, 400, "Bad Request", {"x-request-id": "req_synthetic"},
                                            BytesIO(json.dumps({
                                                "error": "invalid_grant",
                                                "error_reason": "refresh_token_invalidated",
                                                "error_description": "Request credential synthetic-refresh was refused.",
                                                "refresh_token": "synthetic-secret-returned-in-response",
                                            }).encode()))
        with mock.patch.object(connection, "build_opener", return_value=opener):
            with self.assertRaisesRegex(connection.ConnectionError, "^sign_in_again$") as failed:
                connection.read_json(connection.TOKEN_URL, fields={"grant_type": "refresh_token", "refresh_token": "synthetic-refresh"})
        diagnostic = failed.exception.diagnostic
        self.assertEqual(diagnostic["error_code"], "invalid_grant")
        self.assertEqual(diagnostic["request_id"], "req_synthetic")
        self.assertEqual(diagnostic["response_body"]["error_reason"], "refresh_token_invalidated")
        self.assertEqual(diagnostic["response_body"]["error_description"], "Request credential [redacted] was refused.")
        self.assertEqual(diagnostic["response_body"]["refresh_token"], "[redacted]")

    def test_workspace_denial_preserves_the_oauth_error_and_registration_mode(self):
        client_id = "oaiapp_synthetic"
        with ThreadPoolExecutor(max_workers=1) as worker:
            for existing in (None, client_id):
                with self.subTest(existing_registration=bool(existing)):
                    callbacks = []

                    def emit_event(**event):
                        params = {key: values[0] for key, values in parse_qs(urlsplit(event["browser"]).query).items()}
                        self.assertEqual(params["client_id"], existing or connection.DYNAMIC_CLIENT)
                        self.assertEqual(event["registration"], "saved" if existing else "new")
                        self.assertEqual(params.get("id_token_hint"), "synthetic-hint" if existing else None)
                        fields = {"state": params["state"], "error": "access_denied",
                                  "error_reason": "3p_login_workspace_scope_denied",
                                  "request_id": "req_synthetic_workspace"}

                        def callback():
                            with build_opener(ProxyHandler({})).open(params["redirect_uri"] + "?" + urlencode(fields), timeout=2):
                                pass

                        callbacks.append(worker.submit(callback))

                    with mock.patch.object(connection, "LOGIN_TIMEOUT", 4), \
                            mock.patch.object(connection, "emit", side_effect=emit_event), \
                            mock.patch.object(connection, "read_json") as https:
                        with self.assertRaisesRegex(connection.ConnectionError, "^workspace_access_denied$") as failed:
                            connection.authorization(existing, "synthetic-host", id_token_hint="synthetic-hint" if existing else None)
                    callbacks[0].result(timeout=3)
                    https.assert_not_called()
                    self.assertEqual(failed.exception.stage, "callback")
                    self.assertEqual(failed.exception.diagnostic["error_code"], "3p_login_workspace_scope_denied")
                    self.assertEqual(failed.exception.diagnostic["request_id"], "req_synthetic_workspace")

    def test_keeps_verified_registration_without_plan_permission(self):
        directory = Path("/synthetic-profile")
        profile = {"client_id": "oaiapp_synthetic", "subject": "synthetic-subject", "scope": "openid profile email",
                   "id_token": "synthetic-hint"}
        with mock.patch.object(connection, "keyring", side_effect=[b"", b""]) as keyring, \
                mock.patch.object(connection, "host_id", return_value="synthetic-host"), \
                mock.patch.object(connection, "authorization", return_value=profile), \
                mock.patch.object(connection, "read_json") as https:
            with self.assertRaisesRegex(connection.ConnectionError, "^plan_permission_missing$"):
                connection.plan(directory, True)
        https.assert_not_called()
        self.assertEqual(json.loads(keyring.call_args.args[3]), profile)

        with mock.patch.object(connection, "keyring", side_effect=[json.dumps(profile), b""]), \
                mock.patch.object(connection, "host_id", return_value="synthetic-host"), \
                mock.patch.object(connection, "authorization", return_value=profile) as authorize:
            with self.assertRaisesRegex(connection.ConnectionError, "^plan_permission_missing$"):
                connection.plan(directory, True)
        authorize.assert_called_once_with(profile["client_id"], "synthetic-host", request_plan_consent=True,
                                          id_token_hint="synthetic-hint")


if __name__ == "__main__":
    unittest.main()
