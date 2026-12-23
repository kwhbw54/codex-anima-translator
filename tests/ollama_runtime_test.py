"""Test local Ollama startup with synthetic Docker output."""

import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import ollama_runtime


IDENTIFIER = "a" * 64


def ports(port, ip="127.0.0.1"):
    return json.dumps({"11434/tcp": [{"HostIp": ip, "HostPort": port}]})


def config(port="", running="false"):
    return f'{IDENTIFIER}\t/cact-test\t/bin/ollama\t["serve"]\t{running}\t{ports(port)}'


@patch.object(ollama_runtime, "_docker")
class OllamaRuntimeTest(unittest.TestCase):
    def test_start_and_read_assigned_port_by_id(self, docker):
        docker.side_effect = [config(), IDENTIFIER, "true\t" + ports("35801")]
        self.assertEqual(ollama_runtime.ensure_ollama_port("cact-test"), 35801)
        inspect, start, bound = docker.call_args_list
        self.assertEqual(inspect.args[-1], "cact-test")
        self.assertEqual(start.args, ("start", IDENTIFIER))
        self.assertEqual(bound.args[-1], IDENTIFIER)

    def test_running_service_is_not_restarted(self, docker):
        for port in ("", "11434"):
            docker.side_effect = [config(port, "true"), "true\t" + ports("11434")]
            self.assertEqual(ollama_runtime.ensure_ollama_port("cact-test"), 11434)
        self.assertTrue(all(call.args[0] == "inspect" for call in docker.call_args_list))

    def test_reject_ambiguous_or_unrelated_configuration_before_start(self, docker):
        for invalid in (config().replace("/cact-test", "/cact-other"), config().replace("serve", "run"),
                        config().replace("ollama", "another"), config().replace("127.0.0.1", "0.0.0.0"),
                        config().replace(ports(""), "null"), config().replace("[{", "[{}, {"), config("65536")):
            docker.return_value = invalid
            with self.assertRaises(RuntimeError):
                ollama_runtime.ensure_ollama_port("cact-test")
        self.assertTrue(all(call.args[0] == "inspect" for call in docker.call_args_list))

    def test_no_fallback_to_stale_port(self, docker):
        for result in ("true\t" + ports(""), "true\t" + ports("11434", "0.0.0.0"),
                       "false\t" + ports("11434"), "true\t" + ports("12345"), "true\tnull"):
            docker.side_effect = [config("11434", "true"), result]
            with self.assertRaises(RuntimeError):
                ollama_runtime.ensure_ollama_port("cact-test")


if __name__ == "__main__":
    unittest.main()
