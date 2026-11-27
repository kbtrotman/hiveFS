"""Exercise the actual guard entry point; every fixture lives under /tmp."""
import copy
import ctypes
import ctypes.util
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class ConfigurationCLI(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="hg-config-", dir="/tmp")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.path = self.root / "node.json.conf"
        self.binary = os.environ["HIVE_GUARD_BINARY"]
        self.env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin")}
        if "LD_LIBRARY_PATH" in os.environ:
            self.env["LD_LIBRARY_PATH"] = os.environ["LD_LIBRARY_PATH"]
        for option in ('ASAN_OPTIONS','UBSAN_OPTIONS'):
            if option in os.environ:self.env[option]=os.environ[option]
        self.config = self.members(1)
        self.config.update(mode="development", cluster_id=18446744073709551615,
                           storage_node_id=1, data_dir=str(self.root / "node1"))

    @staticmethod
    def members(count):
        return {
            "storage_nodes": [dict(id=i, address="127.0.0.1", guard_port=17000 + i * 10,
                                   stripe_port=17001 + i * 10, capacity_bytes=1 << 40)
                              for i in range(1, count + 1)],
            "raft_members": [dict(id=i, address=f"127.0.0.1:{17002 + i * 10}", role="voter")
                             for i in range(1, count + 1)],
        }

    def run_guard(self, *args, env=None, config=None, check=True):
        self.path.write_text(json.dumps(self.config if config is None else config))
        command = [self.binary, f"--config={self.path}"]
        if check:
            command.append("--check-config")
        return subprocess.run(command + list(args), env=self.env | (env or {}),
                              capture_output=True, text=True, timeout=10)

    def good(self, *args, **kwargs):
        result = self.run_guard(*args, **kwargs)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("no storage was opened or modified", result.stdout)
        return result.stdout

    def bad(self, expected, *args, **kwargs):
        result = self.run_guard(*args, **kwargs)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn(expected, result.stderr)

    def test_development_and_no_filesystem_side_effects(self):
        output = self.good()
        self.assertIn("mode=development", output)
        self.assertIn("cluster_id=18446744073709551615", output)
        self.assertIn("configured_voters=1 required_quorum=1", output)
        self.assertIn("WARNING: DEVELOPMENT", output)
        self.assertFalse((self.root / "node1").exists())
        self.assertEqual(set(self.root.iterdir()), {self.path})

    def test_cluster_test_below_four_nodes(self):
        self.config.update(self.members(3), mode="cluster-test")
        output = self.good()
        self.assertIn("required_quorum=2", output)
        self.assertIn("WARNING: CLUSTER_TEST", output)

    def test_production_default_and_minimum(self):
        self.config.pop("mode")
        self.bad("production requires at least four")
        self.config.update(self.members(4))
        self.assertIn("mode=production", self.good())
        self.config["min_nodes_req"] = 1
        self.bad("production requires at least four")
        self.config["min_nodes_req"] = 5
        self.bad("production requires at least four")

    def test_precedence(self):
        self.config["mode"] = "production"
        self.assertIn("mode=development", self.good(env={"HIVEFS_MODE": "development"}))
        self.assertIn("mode=development", self.good("--mode=development", env={"HIVEFS_MODE": "cluster-test"}))
        self.assertIn("mode=development", self.good("--mode=development", env={"HIVEFS_MODE": "invalid"}))
        self.config["mode"] = "invalid"
        self.assertIn("mode=development", self.good(env={"HIVEFS_MODE": "development"}))
        self.config["mode"] = "production"
        self.bad("production requires", "--mode=production", env={"HIVEFS_MODE": "development"})

    def test_invalid_modes_never_fall_back(self):
        self.bad("invalid option --mode", "--mode=dev")
        self.bad("invalid environment variable HIVEFS_MODE", env={"HIVEFS_MODE": ""})
        self.bad("invalid environment variable HIVEFS_MODE", env={"HIVEFS_MODE": "DEVELOPMENT"})
        self.config["mode"] = 1
        self.bad("invalid JSON field mode")

    def test_config_selection_and_missing_files(self):
        self.path.write_text(json.dumps(self.config))
        result = subprocess.run([self.binary, "--check-config"],
                                env=self.env | {"HIVEFS_CONFIG": str(self.path)}, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.good(env={"HIVEFS_CONFIG": str(self.root / "absent")})
        result = subprocess.run([self.binary, "--check-config", f"--config={self.root / 'absent'}"],
                                env=self.env, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("cannot read configuration", result.stderr)
        self.bad("nonzero cluster_id", config={})

    def test_invalid_numbers_and_identity_aliases(self):
        for value in (-1, 1.5, 1e20, "1", True, 1 << 64):
            with self.subTest(value=value):
                cfg = self.config | {"cluster_id": value}
                self.bad("invalid JSON field cluster_id", config=cfg)
        self.bad("invalid option --node-id", "--node-id=4294967296")
        self.bad("invalid option --listen-port", "--listen-port=65536")
        self.bad("invalid option --cluster-id", "--cluster-id=12garbage")
        self.bad("invalid or conflicting", config=self.config | {"node_id": 2})
        self.config["node_id"] = self.config.pop("storage_node_id")
        self.good()

    def test_legacy_environment_and_cli_network_precedence(self):
        self.config["storage_node_client_connect_timeout_ms"] = 300
        self.assertIn("idle_timeout_ms=400", self.good(env={"WRAP_IDLE_TIMEOUT_MS": "400"}))
        self.assertIn("idle_timeout_ms=500", self.good("--idle-timeout-ms=500", env={"WRAP_IDLE_TIMEOUT_MS": "400"}))
        self.bad("invalid environment variable WRAP_LISTEN_PORT", env={"WRAP_LISTEN_PORT": "abc"})
        self.bad("listener conflicts", env={"WRAP_LISTEN_PORT": "18000"})
        self.bad("invalid IPv4 listener", env={"WRAP_LISTEN_ADDR": "hostname"})

    def test_development_exact_topology(self):
        self.config.update(self.members(2))
        self.bad("exactly one storage node")
        self.config.update(self.members(1))
        self.config["raft_members"][0]["role"] = "learner"
        self.bad("at least one voter")

    def test_invalid_memberships(self):
        self.config.update(self.members(3), mode="cluster-test")
        for field in ("storage_nodes", "raft_members"):
            cfg = copy.deepcopy(self.config)
            cfg[field][1] = copy.deepcopy(cfg[field][0])
            self.bad("duplicate", config=cfg)
        cfg = copy.deepcopy(self.config)
        cfg["raft_members"][0]["id"] = 9
        self.bad("absent from storage", config=cfg)
        cfg = copy.deepcopy(self.config)
        cfg["raft_members"][0]["role"] = "leader"
        self.bad("invalid JSON field raft_members", config=cfg)
        self.bad("explicit storage_nodes", config=self.config | {"raft_members": []})
        self.bad("local node must belong", "--node-id=9")
        cfg = copy.deepcopy(self.config)
        cfg["storage_nodes"][0]["capacity_bytes"] = 0
        self.bad("invalid storage member", config=cfg)
        cfg["storage_nodes"][0]["capacity_bytes"] = 1 << 40
        cfg["storage_nodes"][0]["capcity_bytes"] = 123
        self.bad("invalid JSON field storage_nodes", config=cfg)
        cfg = copy.deepcopy(self.config)
        cfg["raft_members"][0]["id|address"] = 123
        self.bad("invalid JSON field raft_members", config=cfg)
        cfg = copy.deepcopy(self.config)
        cfg["raft_members"][0]["address"] = "127.0.0.2:19000"
        self.bad("conflicts with its storage member", config=cfg)

    def test_conflicting_endpoints(self):
        self.config["raft_members"][0]["address"] = "127.0.0.1:17010"
        self.bad("Raft and storage endpoints overlap")
        self.config["raft_members"][0]["address"] = "127.0.0.1:017012"
        self.good()
        self.config["storage_nodes"][0]["stripe_port"] = 17010
        self.bad("invalid storage member")

    def test_path_validation_and_limits(self):
        for path in ("relative", "/tmp/../hive", "/tmp//node", "/tmp/./node", "/", "/tmp/node/", "/tmp/a\nb"):
            with self.subTest(path=path):
                self.bad("paths must be absolute", "--data-dir=" + path)
        self.bad("isolated data_dir", "--data-dir=/hive")
        self.bad("state paths must be outside", "--kv-dir=/hive/hive_kv")
        self.bad("state directories overlap", f"--kv-dir={self.root}/same", f"--raft-dir={self.root}/same/child")
        self.bad("invalid option --data-dir", "--data-dir=/" + "x" * 300)
        self.bad("within length limits", "--guard-socket=/tmp/" + "s" * 110)
        self.bad("conflicts with configuration", f"--kv-dir={self.root}")
        self.bad("insufficient space for log filenames", "--wbl-dir=/tmp/" + "x" * 225)

    def test_cli_duplicates_and_unknown_arguments(self):
        self.bad("duplicate option --mode", "--mode=development", "--mode=cluster-test")
        self.bad("unknown or duplicate option", "--check-config")
        self.bad("unknown or duplicate option", "--mod=development")
        self.bad("unknown or duplicate option", "--mode")
        self.bad("unknown or duplicate option", f"--config={self.path}")

    def test_malformed_json_and_duplicate_keys(self):
        for text in ('{"mode":"development","mode":"production"}', '{"x":1,}', '[]', '{"mode":'):
            self.path.write_text(text)
            result = subprocess.run([self.binary, "--check-config", f"--config={self.path}"],
                                    env=self.env, capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
        self.path.write_bytes(b"{}\x00")
        result = subprocess.run([self.binary, "--check-config", f"--config={self.path}"],
                                env=self.env, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)

    def test_independent_node_configuration(self):
        self.config.update(self.members(3), mode="cluster-test")
        first = self.good()
        second = self.good("--node-id=2", f"--data-dir={self.root}/node2")
        self.assertIn("listen=0.0.0.0:17010", first)
        self.assertIn("listen=0.0.0.0:17020", second)
        for directory in ("hive_kv", "hive_guard_raft", "hive_wbl", "hive_mcl", "snapshots", "logs", "hive_guard.sock"):
            self.assertIn(str(self.root / "node1" / directory), first)
            self.assertIn(str(self.root / "node2" / directory), second)

    def test_existing_rocksdb_is_never_opened_or_modified(self):
        dbpath = Path(self.config["data_dir"]) / "hive_kv"
        dbpath.parent.mkdir()
        db = ctypes.CDLL(ctypes.util.find_library("rocksdb"))
        db.rocksdb_options_create.restype = ctypes.c_void_p
        db.rocksdb_options_set_create_if_missing.argtypes = [ctypes.c_void_p, ctypes.c_ubyte]
        db.rocksdb_options_destroy.argtypes = [ctypes.c_void_p]
        db.rocksdb_open.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_char_p)]
        db.rocksdb_open.restype = ctypes.c_void_p
        db.rocksdb_writeoptions_create.restype = ctypes.c_void_p
        db.rocksdb_writeoptions_set_sync.argtypes = [ctypes.c_void_p, ctypes.c_ubyte]
        db.rocksdb_writeoptions_destroy.argtypes = [ctypes.c_void_p]
        db.rocksdb_put.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t,
                                   ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_char_p)]
        db.rocksdb_close.argtypes = [ctypes.c_void_p]
        opts = db.rocksdb_options_create()
        db.rocksdb_options_set_create_if_missing(opts, 1)
        error = ctypes.c_char_p()
        handle = db.rocksdb_open(opts, os.fsencode(dbpath), ctypes.byref(error))
        self.assertIsNone(error.value)
        self.assertTrue(handle)
        write_opts = db.rocksdb_writeoptions_create()
        db.rocksdb_writeoptions_set_sync(write_opts, 1)
        db.rocksdb_put(handle, write_opts, b"existing", 8, b"preserve", 8, ctypes.byref(error))
        self.assertIsNone(error.value)
        db.rocksdb_close(handle)
        db.rocksdb_writeoptions_destroy(write_opts)
        db.rocksdb_options_destroy(opts)

        def hashes():
            return {str(p.relative_to(dbpath)): hashlib.sha256(p.read_bytes()).hexdigest()
                    for p in dbpath.rglob("*") if p.is_file()}

        before = hashes()
        self.good()
        self.assertEqual(hashes(), before)
        self.bad("startup/recovery refused", check=False)
        self.assertEqual(hashes(), before)
        self.bad("requires empty isolated stores", "--initialize", check=False)
        self.assertEqual(hashes(), before)
        self.assertFalse((dbpath.parent / "hive_guard_raft").exists())

    def test_no_fake_startup_in_any_mode(self):
        self.bad("startup/recovery refused", check=False)
        self.config.update(self.members(3), mode="cluster-test")
        self.bad("requires cluster_manifest", check=False)
        self.config.update(self.members(4), mode="production")
        self.bad("production startup is disabled", check=False)

    def test_cluster_runtime_options(self):
        self.assertIn("raft_request_timeout_ms=3000",self.good())
        self.assertIn("raft_request_timeout_ms=1400",self.good("--raft-request-timeout-ms=1400"))
        for value in ("0","99","60001","4294967296"):
            self.bad("timeout" if int(value)<2**32 else "invalid option",f"--raft-request-timeout-ms={value}")
        self.config["raft_bind_address"]="127.0.0.2:17012"
        self.assertIn("raft_bind_address=127.0.0.2:17012",self.good())
        self.config["raft_bind_address"]="127.0.0.2:17013"
        self.bad("advertised port")
        self.config.pop("raft_bind_address")
        self.config["cluster_manifest"]=str(Path(self.config["data_dir"])/"hive_kv"/"manifest")
        self.bad("state directory conflicts")

    def test_prepare_cluster_rejects_invalid_actions(self):
        self.bad("--prepare-cluster requires", "--prepare-cluster",check=False)
        self.bad("conflict", "--prepare-cluster")
        self.config.update(self.members(3),mode="cluster-test")
        self.bad("--prepare-cluster requires", "--prepare-cluster",check=False)
        self.assertFalse(Path(self.config["data_dir"]).exists())

    def test_help_does_not_read_configuration(self):
        result = subprocess.run([self.binary, "--help"], env=self.env | {"HIVEFS_CONFIG": "/absent"},
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0)
        self.assertIn("HIVEFS_MODE", result.stdout)
        self.assertIn("production", result.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
