#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Unit tests for splyra-emu gen_release_notes.py and notify_telegram.py."""

import importlib.util
import os
import subprocess
import sys
import tempfile
import unittest

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SCRIPTS_DIR = os.path.join(REPO_ROOT, ".github", "scripts")


def load_module(name: str, filename: str):
    path = os.path.join(SCRIPTS_DIR, filename)
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def git(cwd: str, *args: str) -> str:
    env = os.environ.copy()
    env["GIT_AUTHOR_NAME"] = "Test"
    env["GIT_AUTHOR_EMAIL"] = "test@example.com"
    env["GIT_COMMITTER_NAME"] = "Test"
    env["GIT_COMMITTER_EMAIL"] = "test@example.com"
    proc = subprocess.run(
        ["git", *args],
        cwd=cwd,
        env=env,
        capture_output=True,
        text=True,
        check=True,
    )
    return proc.stdout.strip()


def commit_file(repo: str, rel_path: str, content: str, message: str) -> None:
    full = os.path.join(repo, rel_path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "w", encoding="utf-8") as f:
        f.write(content)
    git(repo, "add", rel_path)
    git(repo, "commit", "-m", message)


class TestEmuReleaseNotes(unittest.TestCase):
    def test_categories_annotated_tag_and_telegram(self) -> None:
        tg = load_module("emu_notify_telegram", "notify_telegram.py")
        with tempfile.TemporaryDirectory() as repo:
            git(repo, "init")
            commit_file(repo, "src/a.cpp", "1\n", "feat(emu): initial unicorn plugin")
            git(repo, "tag", "v0.1.0")
            commit_file(repo, "src/b.cpp", "2\n", "feat(emu): add TPIDR_EL0 stack canary page")
            commit_file(repo, "src/c.cpp", "3\n", "fix(emu): return integer 0 instead of nil")
            commit_file(repo, "README.md", "4\n", "docs: add public quick start guide")
            git(repo, "tag", "-a", "v0.2.0", "-m", "公开版核心修复与 TLS 栈保护支持")

            tg_out = os.path.join(repo, "tg.txt")
            script = os.path.join(SCRIPTS_DIR, "gen_release_notes.py")
            proc = subprocess.run(
                [sys.executable, script, "--tag", "v0.2.0", "--tg-output", tg_out],
                cwd=repo,
                capture_output=True,
                text=True,
                check=True,
            )
            md = proc.stdout
            self.assertIn("### 📌 版本说明", md)
            self.assertIn("公开版核心修复与 TLS 栈保护支持", md)
            self.assertIn("### ✨ 新功能", md)
            self.assertIn("add TPIDR_EL0 stack canary page", md)
            self.assertIn("### 🐛 问题修复", md)
            self.assertIn("return integer 0 instead of nil", md)
            self.assertIn("### 🔧 其他变更", md)
            self.assertIn("add public quick start guide", md)
            self.assertNotIn("initial unicorn plugin", md)
            self.assertIn("/compare/v0.1.0...v0.2.0", md)

            lines = tg.load_notes_lines(tg_out)
            caption = tg.build_caption("emu", "v0.2.0", "splyra-dev/splyra-emu", [], notes_lines=lines)
            self.assertLessEqual(len(caption), tg.MAX_CAPTION_LEN)
            self.assertIn("更新内容", caption)


if __name__ == "__main__":
    unittest.main()
