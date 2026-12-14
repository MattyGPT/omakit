#!/usr/bin/env python3
"""Headless CLI tests for omakit (runs without a Wayland/X11 display)."""

import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


def resolve_binary() -> str:
    if len(sys.argv) > 1 and os.path.isfile(sys.argv[1]):
        return sys.argv[1]
    env_bin = os.environ.get("OMAKIT_BIN")
    if env_bin and os.path.isfile(env_bin):
        return env_bin
    default_bin = Path(__file__).resolve().parent.parent / "build" / "omakit"
    return str(default_bin)


OMAKIT_BIN = resolve_binary()


def run_omakit(*args: str, env_override: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    env = dict(os.environ)
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    env["QT_QPA_PLATFORM"] = "offscreen"
    if env_override:
        env.update(env_override)
    return subprocess.run(
        [OMAKIT_BIN, *args],
        text=True,
        capture_output=True,
        timeout=30,
        env=env,
    )


FIXTURE_MANIFEST = {
    "meta": {
        "schema_version": "1.1",
        "generator_version": "1.1.0",
        "generated_at": "2026-11-28T20:00:00-05:00",
        "semantic_hash": "deadbeef12345678",
        "machine": {
            "hostname": "FixtureBox",
            "user": "tester",
            "omarchy_version": "4.6.0",
            "omarchy_channel": "stable",
        },
    },
    "summary": {"total_items": 2, "by_category": {"packages": 1, "system": 1}, "by_portability": {"portable": 1, "personal": 1}},
    "composite_stacks": [
        {
            "id": "stack:demo",
            "name": "Demo Stack",
            "portability": "portable",
            "summary": "Example composite stack",
            "detect_paths": [],
            "member_ids": ["pkg:omakit-nonexistent-test-pkg"],
            "reinstall_commands": ["omarchy pkg add omakit-nonexistent-test-pkg"],
            "uninstall_commands": ["omarchy pkg drop omakit-nonexistent-test-pkg"],
            "warnings": [],
        }
    ],
    "items": [
        {
            "id": "pkg:omakit-nonexistent-test-pkg",
            "category": "packages",
            "subcategory": "arch-repo",
            "name": "omakit-nonexistent-test-pkg",
            "description": "Synthetic test package",
            "portability": "portable",
            "status": "installed",
            "source": {"type": "pacman-arch", "repo": "extra", "version": "1.0-1"},
            "reinstall": {
                "supported": True,
                "method": "command",
                "commands": ["omarchy pkg add omakit-nonexistent-test-pkg"],
                "requires_elevation": True,
            },
            "uninstall": {
                "supported": True,
                "method": "command",
                "commands": ["omarchy pkg drop omakit-nonexistent-test-pkg"],
                "requires_elevation": True,
            },
            "check_installed": {"type": "pacman_pkg", "target": "omakit-nonexistent-test-pkg", "expected": ""},
            "paths": [],
            "backup_paths": [],
            "warnings": [],
            "stack_ids": ["stack:demo"],
        },
        {
            "id": "fstab:/mnt/private",
            "category": "system",
            "subcategory": "fstab",
            "name": "fstab nfs: /mnt/private",
            "description": "10.0.0.5:/share -> /mnt/private",
            "portability": "personal",
            "status": "active",
            "source": {"type": "etc-fstab"},
            "reinstall": {"supported": False, "method": "manual", "commands": ["# Add to /etc/fstab"]},
            "uninstall": {"supported": False, "method": "manual", "commands": []},
            "check_installed": {"type": "manual", "target": "/etc/fstab", "expected": ""},
            "paths": ["/etc/fstab"],
            "backup_paths": [],
            "warnings": ["System /etc/fstab — manual action only"],
            "stack_ids": [],
        },
    ],
}


class OmakitCliTests(unittest.TestCase):
    def test_version_and_help(self) -> None:
        res = run_omakit("--version")
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn("omakit 0.2.0", res.stdout)

        hres = run_omakit("--help")
        self.assertEqual(hres.returncode, 0, hres.stderr)
        self.assertIn("scan", hres.stdout)
        self.assertIn("diff", hres.stdout)
        self.assertIn("plan", hres.stdout)
        self.assertIn("skill install", hres.stdout)
        self.assertIn("--search", hres.stdout)
        self.assertIn("--sort", hres.stdout)
        self.assertIn("--group", hres.stdout)

    def test_search_flag_missing_argument_fails(self) -> None:
        res = run_omakit("open", "--search")
        self.assertEqual(res.returncode, 1)
        self.assertIn("--search requires a query", res.stderr)

    def test_unknown_command_fails_cleanly(self) -> None:
        res = run_omakit("not-a-command")
        self.assertEqual(res.returncode, 1)
        self.assertIn("unknown command", res.stderr)

    def test_scan_json_and_atomic_output(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out_file = Path(tmp) / "scanned.json"
            res = run_omakit("scan", "--json", "--output", str(out_file))
            self.assertEqual(res.returncode, 0, res.stderr)
            parsed = json.loads(res.stdout)
            self.assertIn("meta", parsed)
            self.assertIn("items", parsed)
            self.assertIn("composite_stacks", parsed)
            self.assertTrue(out_file.is_file())
            self.assertEqual(json.loads(out_file.read_text(encoding="utf-8"))["meta"]["schema_version"], "1.2")

            bad_sort = run_omakit("scan", "--sort", "bogus_mode")
            self.assertEqual(bad_sort.returncode, 1)
            self.assertIn("invalid sort mode", bad_sort.stderr)

    def test_diff_json_and_missing_file(self) -> None:
        missing = run_omakit("diff", "/nonexistent/omakit-missing.json", "--json")
        self.assertEqual(missing.returncode, 1)
        self.assertTrue(missing.stderr.strip())

        with tempfile.TemporaryDirectory() as tmp:
            mf = Path(tmp) / "fixture.json"
            mf.write_text(json.dumps(FIXTURE_MANIFEST), encoding="utf-8")

            res = run_omakit("diff", str(mf), "--json")
            self.assertEqual(res.returncode, 0, res.stderr)
            payload = json.loads(res.stdout)
            self.assertEqual(payload["source_host"], "FixtureBox")
            self.assertEqual(payload["total_items"], 2)
            by_id = {it["id"]: it for it in payload["items"]}
            self.assertEqual(by_id["pkg:omakit-nonexistent-test-pkg"]["live_status"], "not_installed")
            self.assertEqual(by_id["fstab:/mnt/private"]["live_status"], "manual_only")

            port_only = run_omakit("diff", str(mf), "--json", "--portability", "portable")
            self.assertEqual(port_only.returncode, 0, port_only.stderr)
            self.assertEqual(json.loads(port_only.stdout)["total_items"], 1)

            sorted_diff = run_omakit(
                "diff", str(mf), "--json", "--sort", "status", "--group", "auto", "--status", "not_installed"
            )
            self.assertEqual(sorted_diff.returncode, 0, sorted_diff.stderr)
            sp = json.loads(sorted_diff.stdout)
            self.assertEqual(sp["sort_mode"], "status")
            self.assertEqual(sp["total_items"], 1)
            self.assertEqual(sp["items"][0]["drift_direction"], "only_manifest")
            self.assertEqual(sp["items"][0]["section_group"], "not_installed")
            self.assertTrue(sp["items"][0]["manifest_updated_at"])

            # --check exits 2 when drift (not_installed) exists, 0 when only manual/in-sync items match
            chk_drift = run_omakit("diff", str(mf), "--check", "--portability", "portable", "--json")
            self.assertEqual(chk_drift.returncode, 2)
            self.assertTrue(json.loads(chk_drift.stdout)["drift_detected"])

            chk_ok = run_omakit("diff", str(mf), "--check", "--portability", "personal", "--json")
            self.assertEqual(chk_ok.returncode, 0, chk_ok.stderr)
            self.assertFalse(json.loads(chk_ok.stdout)["drift_detected"])

            # show subcommand
            shown = run_omakit("show", "pkg:omakit-nonexistent-test-pkg", "--manifest", str(mf), "--json")
            self.assertEqual(shown.returncode, 0, shown.stderr)
            spay = json.loads(shown.stdout)
            self.assertEqual(spay["id"], "pkg:omakit-nonexistent-test-pkg")
            self.assertIn("plain_summary", spay)
            self.assertIn("safety_summary", spay)
            self.assertIn("timestamps", spay)

    def test_history_backups_and_restore_cli(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = Path(tmp) / "state"
            config_dir = Path(tmp) / "config"
            target_file = Path(tmp) / "sample.conf"
            target_file.write_text("k=current\n", encoding="utf-8")

            # Seed a valid backup snapshot inside isolated OMAKIT_STATE_DIR
            bdir = state_dir / "backups" / "20261214T120000000Z-sample"
            (bdir / "files").mkdir(parents=True)
            (bdir / "files" / "000-sample.conf").write_text("k=backedup\n", encoding="utf-8")
            (bdir / "metadata.json").write_text(
                json.dumps(
                    {
                        "version": 1,
                        "backupId": bdir.name,
                        "timestamp": "2026-12-14T12:00:00.000Z",
                        "itemId": "config:sample",
                        "itemName": "sample.conf",
                        "entries": [
                            {
                                "originalPath": str(target_file),
                                "displayPath": str(target_file),
                                "backupRelPath": "files/000-sample.conf",
                                "isDir": False,
                                "isSymlink": False,
                                "mode": 0o644,
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )
            env = {"OMAKIT_STATE_DIR": str(state_dir), "OMAKIT_CONFIG_DIR": str(config_dir)}

            blist = run_omakit("backups", "--json", env_override=env)
            self.assertEqual(blist.returncode, 0, blist.stderr)
            bdata = json.loads(blist.stdout)
            self.assertEqual(bdata["count"], 1)
            self.assertGreater(bdata["total_bytes"], 0)

            rdiff = run_omakit("restore", bdir.name, "--diff", "--json", env_override=env)
            self.assertEqual(rdiff.returncode, 0, rdiff.stderr)
            rdata = json.loads(rdiff.stdout)
            self.assertTrue(rdata["dry_run"])
            self.assertEqual(rdata["entries"][0]["status"], "modified")
            self.assertIn("+k=backedup", rdata["entries"][0]["unified_diff"])
            self.assertEqual(target_file.read_text(encoding="utf-8"), "k=current\n")

            rapply = run_omakit("restore", bdir.name, "--yes", "--json", env_override=env)
            self.assertEqual(rapply.returncode, 0, rapply.stderr)
            self.assertTrue(json.loads(rapply.stdout)["restored"])
            self.assertEqual(target_file.read_text(encoding="utf-8"), "k=backedup\n")

            hist = run_omakit("history", "--json", env_override=env)
            self.assertEqual(hist.returncode, 0, hist.stderr)
            hdata = json.loads(hist.stdout)
            self.assertEqual(hdata["count"], 1)
            self.assertEqual(hdata["entries"][0]["action"], "restore")
            self.assertTrue(hdata["entries"][0]["success"])

    def test_plan_install_uninstall_and_unknown_id(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mf = Path(tmp) / "fixture.json"
            mf.write_text(json.dumps(FIXTURE_MANIFEST), encoding="utf-8")

            inst = run_omakit("plan", "install", "pkg:omakit-nonexistent-test-pkg", "--manifest", str(mf), "--json")
            self.assertEqual(inst.returncode, 0, inst.stderr)
            inst_data = json.loads(inst.stdout)
            self.assertEqual(inst_data["action"], "install")
            self.assertGreaterEqual(len(inst_data["steps"]), 1)

            uninst = run_omakit("plan", "uninstall", "fstab:/mnt/private", "--manifest", str(mf), "--json")
            self.assertEqual(uninst.returncode, 0, uninst.stderr)
            uninst_data = json.loads(uninst.stdout)
            self.assertFalse(uninst_data["automated"])

            bad = run_omakit("plan", "install", "pkg:does-not-exist-in-manifest", "--manifest", str(mf), "--json")
            self.assertEqual(bad.returncode, 1)
            self.assertIn("unknown item or stack ID", bad.stderr)

    def test_skill_install_into_temp_home(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            res = run_omakit("skill", "install", env_override={"HOME": tmp})
            self.assertEqual(res.returncode, 0, res.stderr)
            skill_file = Path(tmp) / ".agents" / "skills" / "omakit" / "SKILL.md"
            self.assertTrue(skill_file.is_file())
            self.assertIn("omakit scan --json", skill_file.read_text(encoding="utf-8"))

    def test_pkexec_pacman_bridge_allowlist(self) -> None:
        ok = run_omakit("--pkexec-pacman", "-v")
        self.assertEqual(ok.returncode, 0, ok.stderr)

        refused = run_omakit("--pkexec-pacman", "/usr/bin/rm", "-rf", "/tmp/nope")
        self.assertEqual(refused.returncode, 1)
        self.assertIn("refused non-pacman command", refused.stderr)

    def test_phase3_export_bundle_and_pull_cli(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out_json = Path(tmp) / "exported.json"
            exp = run_omakit("export", str(out_json), "--embed-payloads", "--json")
            self.assertEqual(exp.returncode, 0, exp.stderr)
            edata = json.loads(exp.stdout)
            self.assertTrue(out_json.is_file())
            self.assertTrue(edata["embed_payloads"])
            self.assertGreaterEqual(edata["item_count"], 0)

            bundle_path = Path(tmp) / "test.omakit-bundle.tar.zst"
            bexp = run_omakit("bundle", "export", str(bundle_path), "--json")
            self.assertEqual(bexp.returncode, 0, bexp.stderr)
            bdata = json.loads(bexp.stdout)
            self.assertTrue(bundle_path.is_file())
            self.assertGreater(bdata["bundle_bytes"], 0)

            binsp = run_omakit("bundle", "inspect", str(bundle_path), "--json")
            self.assertEqual(binsp.returncode, 0, binsp.stderr)
            idata = json.loads(binsp.stdout)
            self.assertEqual(idata["item_count"], bdata["item_count"])
            self.assertEqual(idata["payload_file_count"], bdata["payload_file_count"])

            bdiff = run_omakit("diff", str(bundle_path), "--json")
            self.assertEqual(bdiff.returncode, 0, bdiff.stderr)
            ddata = json.loads(bdiff.stdout)
            self.assertIn("items", ddata)

            # Pull dry-run & --output against fixture manifest
            mf = Path(tmp) / "fixture.json"
            mf.write_text(json.dumps(FIXTURE_MANIFEST), encoding="utf-8")
            pulled_out = Path(tmp) / "pulled.json"
            pull_res = run_omakit("pull", str(mf), "--all", "--output", str(pulled_out), "--json")
            self.assertEqual(pull_res.returncode, 0, pull_res.stderr)
            pdata = json.loads(pull_res.stdout)
            self.assertTrue(pdata["wrote_file"])
            self.assertTrue(pulled_out.is_file())


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
