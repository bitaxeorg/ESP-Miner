#!/usr/bin/env python3
"""Seed GitHub release notes and append Co-authored-by credits."""

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

BOT_EMAIL_SUFFIXES = (
    "@anthropic.com",
    "[bot]@users.noreply.github.com",
)
BOT_EMAILS = {
    "noreply@openai.com",
    "noreply@github.com",
    "noreply@google.com",
    "cursoragent@cursor.com",
}
GRAPHQL_BATCH_SIZE = 50


def run(cmd: list[str], *, input_text: str | None = None) -> str:
    res = subprocess.run(cmd, input=input_text, text=True, capture_output=True)
    if res.returncode != 0:
        sys.stderr.write(res.stderr or f"Command failed: {' '.join(cmd)}\n")
        sys.exit(res.returncode)
    return res.stdout


def git_ref_exists(ref: str) -> bool:
    return subprocess.run(["git", "rev-parse", "--verify", "--quiet", ref], capture_output=True).returncode == 0


def is_bot(email: str, login: str | None) -> bool:
    if email in BOT_EMAILS or any(email.endswith(s) for s in BOT_EMAIL_SUFFIXES):
        return True
    if login and login.endswith("[bot]"):
        return True
    return False


def format_authors(authors: list[str]) -> str:
    if len(authors) == 1:
        return authors[0]
    if len(authors) == 2:
        return f"{authors[0]} and {authors[1]}"
    return ", ".join(authors[:-1]) + f", and {authors[-1]}"


def find_coauthored_commits(prev_ref: str, end_ref: str) -> list[tuple[str, str]]:
    out = run([
        "git", "log", f"{prev_ref}..{end_ref}",
        "-i", "--grep=co-authored-by:",
        "--format=%H%x1f%s",
    ])
    commits: list[tuple[str, str]] = []
    for line in out.splitlines():
        if "\x1f" not in line:
            continue
        sha, subject = line.split("\x1f", 1)
        prs = re.findall(r"#(\d+)", subject)
        if prs:
            commits.append((sha, prs[-1]))
    return commits


def resolve_commit_authors(repo: str, shas: list[str]) -> dict[str, list[dict]]:
    owner, name = repo.split("/", 1)
    resolved: dict[str, list[dict]] = {}
    for start in range(0, len(shas), GRAPHQL_BATCH_SIZE):
        batch = shas[start : start + GRAPHQL_BATCH_SIZE]
        fields = [
            f'c{i}: object(oid: "{sha}") {{ ... on Commit {{ '
            f'oid authors(first: 20) {{ nodes {{ name email user {{ login }} }} }} }} }}'
            for i, sha in enumerate(batch)
        ]
        query = f'query {{ repository(owner: "{owner}", name: "{name}") {{ ' + " ".join(fields) + " } }"
        raw = run(["gh", "api", "graphql", "-f", f"query={query}"])
        data = json.loads(raw).get("data", {}).get("repository", {})
        for obj in data.values():
            if obj and "oid" in obj:
                resolved[obj["oid"]] = obj.get("authors", {}).get("nodes", [])
    return resolved


def seen_before(prev_ref: str, login: str, names: set[str], emails: set[str], existing_notes_text: str) -> bool:
    if re.search(rf"(?i)(?<![A-Za-z0-9-])@{re.escape(login)}(?![A-Za-z0-9-])", existing_notes_text):
        return True
    for needle in sorted(emails | names | {login}):
        if not needle:
            continue
        res = subprocess.run(
            ["git", "log", prev_ref, "-n", "1", "-i", f"--author={needle}", "--format=%H"],
            capture_output=True, text=True,
        )
        if res.stdout.strip():
            return True
        res = subprocess.run(
            ["git", "log", prev_ref, "-n", "1", "-i", f"--grep={needle}", "--format=%H"],
            capture_output=True, text=True,
        )
        if res.stdout.strip():
            return True
    return False


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tag", help="Release tag name (e.g. v2.16.0 or v2.16.0rc0)")
    parser.add_argument("--previous", required=True, help="Previous release tag (e.g. v2.15.0)")
    parser.add_argument("--target", help="Target branch/commit/tag for git log and GitHub generate-notes")
    parser.add_argument("--repo", default="bitaxeorg/ESP-Miner", help="GitHub repository (owner/name)")
    parser.add_argument("-o", "--output", help="Write output to this file instead of stdout")
    args = parser.parse_args()

    api_cmd = [
        "gh", "api", f"repos/{args.repo}/releases/generate-notes",
        "-f", f"tag_name={args.tag}",
        "-f", f"previous_tag_name={args.previous}",
        "--jq", ".body",
    ]
    if args.target and not git_ref_exists(args.tag):
        api_cmd.extend(["-f", f"target_commitish={args.target}"])

    body = run(api_cmd).replace("\r\n", "\n").rstrip("\n") + "\n"

    end_ref = args.target or (args.tag if git_ref_exists(args.tag) else "HEAD")
    commits = find_coauthored_commits(args.previous, end_ref)
    if not commits:
        write_output(body, args.output)
        return

    authors_by_sha = resolve_commit_authors(args.repo, [sha for sha, _ in commits])

    pr_extras: dict[str, list[tuple[str, str | None, str, str]]] = {}
    for sha, pr in commits:
        for node in authors_by_sha.get(sha, []):
            email = (node.get("email") or "").strip().lower()
            name = (node.get("name") or "").strip()
            login = (node.get("user") or {}).get("login")
            if is_bot(email, login):
                continue
            ident = f"@{login}" if login else name
            if not ident:
                continue
            pr_extras.setdefault(pr, []).append((ident, login, name, email))

    repo_url = f"https://github.com/{args.repo}"
    line_re = re.compile(rf"^(\* .+ by )(@\S+)( in {re.escape(repo_url)}/pull/(\d+))$")

    added_logins: dict[str, tuple[str, str, set[str], set[str]]] = {}
    out_lines: list[str] = []
    for line in body.splitlines():
        m = line_re.match(line)
        if m and m.group(4) in pr_extras:
            prefix, primary, suffix, pr = m.groups()
            credits = [primary]
            seen = {primary.lower()}
            for ident, login, name, email in pr_extras[pr]:
                key = ident.lower()
                if key in seen:
                    continue
                seen.add(key)
                credits.append(ident)
                if login:
                    lk = login.lower()
                    if lk not in added_logins:
                        added_logins[lk] = (login, pr, set(), set())
                    if name:
                        added_logins[lk][2].add(name)
                    if email:
                        added_logins[lk][3].add(email)
            line = f"{prefix}{format_authors(credits)}{suffix}"
        out_lines.append(line)

    result = "\n".join(out_lines) + "\n"

    notes_dir = Path("doc/release-notes")
    existing_chunks: list[str] = []
    out_path = Path(args.output).resolve() if args.output else None
    base_match = re.match(r"^(v[0-9]+\.[0-9]+\.[0-9]+)", args.tag)
    base_filename = f"{base_match.group(1)}.md" if base_match else None
    if notes_dir.is_dir():
        for p in sorted(notes_dir.glob("*.md")):
            if (out_path and p.resolve() == out_path) or p.name == base_filename:
                continue
            existing_chunks.append(p.read_text(encoding="utf-8", errors="ignore"))
    existing_notes_text = "\n".join(existing_chunks)

    already_new = {
        m.lower()
        for m in re.findall(r"^\* (@\S+) made their first contribution in ", result, re.MULTILINE)
    }
    new_contrib_lines: list[str] = []
    for lk, (login, pr, names, emails) in added_logins.items():
        if f"@{lk}" in already_new:
            continue
        if not seen_before(args.previous, login, names, emails, existing_notes_text):
            new_contrib_lines.append(f"* @{login} made their first contribution in {repo_url}/pull/{pr}")

    if new_contrib_lines:
        addition = "\n".join(new_contrib_lines)
        if "\n## New Contributors\n" in result:
            result = re.sub(
                r"(\n\n\*\*Full Changelog\*\*:)",
                f"\n{addition}\\1",
                result,
                count=1,
            )
        else:
            result = re.sub(
                r"(\n\n\*\*Full Changelog\*\*:)",
                f"\n\n## New Contributors\n{addition}\\1",
                result,
                count=1,
            )

    write_output(result, args.output)


def write_output(text: str, output: str | None) -> None:
    if output:
        Path(output).parent.mkdir(parents=True, exist_ok=True)
        Path(output).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
