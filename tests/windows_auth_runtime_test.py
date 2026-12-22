"""Exercise the staged Windows helper with ephemeral, synthetic data only."""

import importlib.util
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import jwt
from cryptography.hazmat.primitives.asymmetric import ec


runtime = Path(sys.executable).parent
spec = importlib.util.spec_from_file_location("connection", runtime.parent / "cact-openai-connection.py")
connection = importlib.util.module_from_spec(spec)
spec.loader.exec_module(connection)


class WindowsAuthRuntimeTest(unittest.TestCase):
    def test_windows_profile_is_protected_and_isolated(self):
        with TemporaryDirectory() as temporary:
            directory = Path(temporary)
            value = b'{"subject":"synthetic-windows-user"}'
            connection.keyring("store", directory, "plan", value)
            self.assertNotIn(value, (directory / "openai-plan.dpapi").read_bytes())
            self.assertEqual(connection.keyring("lookup", directory, "plan"), value)
            self.assertEqual(connection.keyring("lookup", directory, "plan-" + "a" * 32), b"")
            gemini = b"synthetic-gemini-key"
            connection.keyring("store", directory, "gemini-key", gemini)
            self.assertNotIn(gemini, (directory / "gemini-key.dpapi").read_bytes())
            self.assertEqual(connection.keyring("lookup", directory, "gemini-key"), gemini)
            connection.keyring("clear", directory, "gemini-key")
            self.assertEqual(connection.keyring("lookup", directory, "gemini-key"), b"")
            self.assertEqual(connection.keyring("lookup", directory, "plan"), value)

    def test_identity_validation_with_bundled_libraries(self):
        self.assertTrue(sys.flags.isolated)
        self.assertTrue(Path(jwt.__file__).is_relative_to(runtime))
        key = ec.generate_private_key(ec.SECP256R1())
        jwk = jwt.algorithms.ECAlgorithm.to_jwk(key.public_key(), as_dict=True)
        jwk.update(kid="synthetic", alg="ES256")
        claims = {"iss": connection.ISSUER, "aud": "synthetic-client", "sub": "synthetic-user",
                  "nonce": "synthetic-nonce", "exp": connection.epoch() + 120}
        signed = jwt.encode(claims, key, algorithm="ES256", headers={"kid": jwk["kid"]})
        metadata = {"issuer": connection.ISSUER, "jwks_uri": connection.ISSUER + "/synthetic-keys"}
        with patch.object(connection, "read_json", side_effect=[metadata, {"keys": [jwk]}]):
            self.assertEqual(connection.verified_identity(signed, claims["aud"], claims["nonce"]), claims)


if __name__ == "__main__":
    unittest.main()
