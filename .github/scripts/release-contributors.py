"""Render the contributor section for one FSPlayer release range."""

import json
import re
import subprocess
import sys
from html import escape


MAINTAINER_EMAILS = {
    "qianlongxu@gmail.com", "qianlongxu@sohu-inc.com", "summerhanada@163.com",
    "debugly@icloud.com",
}

AUTHORS_QUERY = """
query($owner: String!, $repo: String!, $oid: GitObjectID!, $endCursor: String) {
  repository(owner: $owner, name: $repo) {
    object(oid: $oid) {
      ... on Commit {
        authors(first: 100, after: $endCursor) {
          nodes { email user { login url avatarUrl(size: 80) } }
          pageInfo { hasNextPage endCursor }
        }
      }
    }
  }
}
"""


def release_authors(revision_range):
    # Keep one representative commit per email, including co-author trailers.
    commits = subprocess.check_output([
        "git", "log", "--no-merges", "-z",
        "--format=%H%n%an <%ae>%n%(trailers:key=Co-authored-by,valueonly,unfold)",
        revision_range, "--",
    ]).decode("utf-8", errors="replace")
    authors = {}
    for record in commits.split("\0"):
        if not record:
            continue
        oid, *identities = record.splitlines()
        for identity in identities:
            match = re.fullmatch(r"(.*?)\s*<([^<>]+)>", identity)
            if not match:
                continue
            name, email = match.groups()
            email = email.casefold()
            if email in MAINTAINER_EMAILS or re.fullmatch(r"(?:\d+\+)?debugly@users\.noreply\.github\.com", email):
                continue
            if name.casefold().endswith("[bot]") or email.endswith("[bot]@users.noreply.github.com"):
                continue
            if not name or name.casefold() == email:
                name = email.split("@", 1)[0]
            authors.setdefault(email, (name, oid))
    return authors


def github_profiles(oid):
    pages = json.loads(subprocess.check_output([
        "gh", "api", "graphql", "--paginate", "--slurp",
        "-F", "owner={owner}", "-F", "repo={repo}", "-f", f"oid={oid}", "-f", f"query={AUTHORS_QUERY}",
    ]))
    return {
        actor["email"].casefold(): actor["user"]
        for page in pages
        for actor in page["data"]["repository"]["object"]["authors"]["nodes"]
        if actor.get("email")
    }


def contributors_section(revision_range):
    profiles = {}
    contributors = {}
    authors = release_authors(revision_range)
    for oid in dict.fromkeys(oid for _, oid in authors.values()):
        profiles.update(github_profiles(oid))
    for email, (name, _) in authors.items():
        user = profiles.get(email)
        if user:
            login = user["login"]
            if login.casefold() == "debugly" or login.casefold().endswith("[bot]"):
                continue
            contributors[("github", login.casefold())] = (login, user)
        else:
            # A Git signature can exist without a GitHub account or profile URL.
            contributors[("git", email)] = (name, None)
    if not contributors:
        return

    people = sorted(contributors.values(), key=lambda person: person[0].casefold())
    avatars = [
        f'<a href="{escape(user["url"])}"><img src="{escape(user["avatarUrl"])}" '
        f'width="40" height="40" alt="{escape(name)}" /></a>'
        for name, user in people if user
    ]
    names = [escape(name) for name, _ in people]
    if len(names) > 3:
        names = [*names[:2], f"{len(names) - 2} other contributors"]
    if len(names) == 3:
        summary = f"{names[0]}, {names[1]}, and {names[2]}"
    else:
        summary = " and ".join(names)

    print("## Contributors\n")
    if avatars:
        print("<p>" + " ".join(avatars) + "</p>\n")
    print(f"<p>{summary}</p>\n")


if __name__ == "__main__":
    contributors_section(sys.argv[1])
