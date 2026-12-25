"""The part of claude-guard-bash.sh that needs to understand the command line:
ways around the git hooks, and loops that wait for a program by its name.
Reads the command on stdin; prints the reason and exits 1 to refuse the first,
3 to refuse the second, exits 0 to allow.

The name of the setting for the hooks folder (core.hooksPath) is refused
unless every place it stands in is known to be harmless: `git config` that only
reads it, or plain text (a commit message, a search, a note). Cases:
test_guard_bash.py.

This keeps an agent from a shortcut; it is not a sandbox. It sees one command
at a time and no file contents, so it does not know what a script written
earlier does, or that a folder is a clone without the hooks.
"""

import fnmatch
import os
import posixpath
import re
import sys

NAME = "core.hookspath"
REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
SHELLS = {"sh", "bash", "zsh", "dash", "ksh", "eval", ".", "source"}
# They print, search or store their arguments and input, and run nothing.
TEXT = {"echo", "printf", "cat", "grep", "egrep", "fgrep", "rg", "ag", "ack", "bat", "head", "tail", "sort",
        "uniq", "wc", "jq", "cut", "tr", "less", "diff", "ls", "test", "[", "[[", ":", "true", "tee", "cd",
        "pushd", "pbcopy", "gh", "column", "nl", "stat", "file", "shasum", "md5", "cmp", "strings",
        "shellcheck"}
READERS = (TEXT | {"xxd", "od", "realpath", "basename", "dirname", "readlink", "du", "md5sum", "sha256sum"}) \
    - {"tee", "gh"}
# Their last argument is what they write.
COPIERS = {"cp", "ln", "install", "rsync", "scp", "ditto"}
GIT_TEXT = {"commit", "log", "grep", "show", "diff", "blame", "tag", "notes", "shortlog", "rev-list"}
# Plumbing that makes commits, moves branches or pushes without the hooks.
GIT_PLUMBING = {"commit-tree", "fast-import", "send-pack", "http-push", "update-ref"}
GIT_HOOKED = {"commit", "push", "merge", "am", "rebase", "cherry-pick", "revert", "pull"}
WRAPPERS = {"command", "exec", "nohup", "time", "sudo", "builtin", "nice", "caffeinate", "timeout",
            "gtimeout", "setsid", "stdbuf", "if", "then", "else", "elif", "while", "until", "do", "!", "{"}
NOTE = re.compile(r"\.(md|markdown|txt|rst|adoc|log)$|^/dev/(null|stdout|stderr)$|^&?\d$|^-$")
GIT_FILE = re.compile(r"(^|/)(\.git/(config|config\.worktree|modules/.*)|\.gitconfig|git/config"
                      r"|\.githooks(/.*)?)$")
GIT_FILES = (".git/config", ".git/config.worktree", ".gitconfig", ".githooks", ".githooks/pre-commit",
             ".githooks/pre-merge-commit", ".githooks/pre-push")
# Python that starts a program, or may: what it starts is not looked at.
STARTS = re.compile(r"(system|popen|exec\w*|spawn\w*|eval|(?<!re\.)compile|getattr|import_module|__import__)\s*\("
                    r"|\.\s*(system|popen|exec[lv]\w*|(posix_)?spawn\w*)\b|from\s+(os|posix)\s+import\b(?!\s+path\s*$)"
                    r"|__dict__|import[^\n]*(system|popen|exec|spawn)|subprocess|runpy|\bpty\b", re.I | re.M)


class Refuse(Exception):
    pass


class Unclear(Exception):
    """The command line could not be taken apart."""


HIDDEN = "\0"  # stands in a word for what $(...) puts there


class Word:
    """globs: it has *, ? or {a,b} outside quotes. output: it is <(...)."""

    def __init__(self, text=""):
        self.text, self.globs, self.output = text, False, False


class Simple:
    """One command: its words, where its output goes, the text it is fed."""

    def __init__(self):
        self.words, self.redirects, self.input = [], [], ""
        self.piped_into, self.piped_from = [], []
        self.inner = []  # the text of the $(...) in it


def closing(s, i, opening, close):
    """Index after the bracket that closes the one before s[i]."""
    depth = 1
    while i < len(s):
        c = s[i]
        if c == "\\":
            i += 1
        elif c == "'" and close == ")":
            i = s.find("'", i + 1)
            if i < 0:
                raise Unclear
        elif c == '"' and close == ")":
            i += 1
            while s[i:i + 1] != '"':
                if i >= len(s):
                    raise Unclear
                i += 2 if s[i] == "\\" else 1
        elif close == ")" and s.startswith("<<", i) and s[i + 2:i + 3] != "<" and s[i - 1] != "<":
            # A heredoc: its text may hold quotes and brackets. (<< in $((...))
            # is a shift, but there is nothing to run in there.)
            mark = re.match(r"<<-?\s*[\\'\"]?(\w+)", s[i:])
            end = mark and re.search(rf"\n\t*{mark.group(1)}(?=\n|$)", s[i:])
            if end:
                i += end.end() - 1
        elif c == opening and opening != close:
            depth += 1
        elif c == close:
            depth -= 1
            if not depth:
                return i + 1
        i += 1
    raise Unclear


def unescape(text):
    """The inside of $'...'."""
    def char(m):
        t = m.group(1)
        if t[0] in "xuU" and len(t) > 1:
            return chr(min(int(t[1:], 16), sys.maxunicode))
        if t[0] in "01234567":
            return chr(int(t, 8) & 255)
        return {"n": "\n", "t": "\t", "r": "\r"}.get(t, t)
    return re.sub(r"\\(x[0-9a-fA-F]{1,2}|u[0-9a-fA-F]{1,4}|U[0-9a-fA-F]{1,6}|[0-7]{1,3}|.)", char, text, flags=re.S)


class Parser:
    """Takes a command line apart into simple commands. `inner` collects the
    text of $(...), `...` and <(...), which are commands too."""

    def __init__(self, s):
        self.s, self.i = s, 0
        self.done, self.pipeline, self.inner, self.heredocs = [], [], [], []
        self.cmd, self.word, self.target = Simple(), None, None
        self.outer = self.seen = 0  # how much of `done` is not from `inner`, how much of `inner` has an owner

    def end_word(self):
        if self.word is None:
            return
        if self.target == "<<":
            self.heredocs.append((self.cmd, self.word.text))
        elif self.target == "<<<":
            self.cmd.input += self.word.text
        elif self.target:
            self.cmd.redirects.append((self.target, self.word))
        else:
            self.cmd.words.append(self.word)
        self.word = self.target = None

    def end_command(self, pipe=False):
        self.end_word()
        self.cmd.inner, self.seen = self.inner[self.seen:], len(self.inner)
        if self.cmd.words or self.cmd.redirects:
            for earlier in self.pipeline:
                earlier.piped_into.append(self.cmd)
                self.cmd.piped_from.append(earlier)
            self.done.append(self.cmd)
            self.pipeline.append(self.cmd)
        if not pipe:
            self.pipeline = []
        self.cmd = Simple()

    def expansion(self):
        """An expansion at s[i]: its text goes to `inner` when it runs."""
        s, i = self.s, self.i
        if s.startswith("$((", i):
            self.i = closing(s, i + 2, "(", ")")
            self.word.text += HIDDEN
        elif s.startswith("$(", i):
            self.i = closing(s, i + 2, "(", ")")
            self.inner.append(s[i + 2:self.i - 1])
            self.word.text += HIDDEN
        elif s.startswith("${", i):
            self.i = closing(s, i + 2, "{", "}")
            self.word.text += s[i:self.i]
        elif s[i] == "`":
            self.i = closing(s, i + 1, "`", "`")
            self.inner.append(s[i + 1:self.i - 1].replace("\\`", "`"))
            self.word.text += HIDDEN
        else:
            self.word.text += "$"
            self.i += 1

    def double_quoted(self):
        s = self.s
        self.i += 1
        while s[self.i:self.i + 1] != '"':
            if self.i >= len(s):
                raise Unclear
            c, after = s[self.i], s[self.i + 1:self.i + 2]
            if c == "\\":
                if after != "\n":
                    self.word.text += after if after in tuple('"\\$`') else c + after
                self.i += 2
            elif c in "$`":
                self.expansion()
            else:
                self.word.text += c
                self.i += 1
        self.i += 1

    def bodies(self):
        """The heredocs that start on the line after their command."""
        for owner, mark in self.heredocs:
            body = []
            while self.i < len(self.s):
                line = self.s[self.i:].partition("\n")[0]
                self.i += len(line) + 1
                if line.strip("\t") == mark:
                    break
                body.append(line)
            owner.input += "\n".join(body)
            # $(...) runs in an unquoted heredoc; look inside in any case.
            for m in re.finditer(r"\$\(", owner.input):
                try:
                    end = closing(owner.input, m.end(), "(", ")")
                    self.inner.append(owner.input[m.end():end - 1])
                except Unclear:
                    pass
        self.heredocs = []

    def redirect(self):
        s = self.s
        if s[self.i + 1:self.i + 2] == "(":
            self.word = self.word or Word()
            self.word.output = True
            end = closing(s, self.i + 2, "(", ")")
            self.inner.append(s[self.i + 2:end - 1])
            self.i = end
            return
        if self.word is not None and self.word.text.isdigit():
            self.word = None  # the 2 of 2>
        self.end_word()
        for mark, target in (("<<<", "<<<"), ("<<-", "<<"), ("<<", "<<"), (">>", ">"), (">|", ">"),
                             ("<>", ">"), (">", ">"), ("<", "<")):
            if s.startswith(mark, self.i):
                self.target = target
                self.i += len(mark)
                break
        if s[self.i:self.i + 1] == "&":  # >&1
            self.word = Word("&")
            self.i += 1

    def run(self):
        s = self.s
        while self.i < len(s):
            c = s[self.i]
            if c == "\n":
                self.end_command()
                self.i += 1
                self.bodies()
            elif c in " \t":
                self.end_word()
                self.i += 1
            elif c == "#" and self.word is None:
                self.i += len(s[self.i:].partition("\n")[0])
            elif s.startswith("&>", self.i):
                self.end_word()
                self.i += 1
            elif c in ";&|()":
                double = s[self.i:self.i + 2] in ("||", "&&")
                self.end_command(pipe=c == "|" and not double)
                self.i += 2 if double or s.startswith("|&", self.i) else 1
            elif c in "<>":
                self.redirect()
            elif s.startswith("\\\n", self.i):
                self.i += 2
            else:
                self.word = self.word or Word()
                if c == "\\":
                    self.word.text += s[self.i + 1:self.i + 2]
                    self.i += 2
                elif s.startswith("$'", self.i):
                    m = re.compile(r"\$'((?:[^'\\]|\\.)*)'", re.S).match(s, self.i)
                    if not m:
                        raise Unclear
                    self.word.text += unescape(m.group(1))
                    self.i = m.end()
                elif c == "'":
                    end = s.find("'", self.i + 1)
                    if end < 0:
                        raise Unclear
                    self.word.text += s[self.i + 1:end]
                    self.i = end + 1
                elif c == '"':
                    self.double_quoted()
                elif c in "$`":
                    self.expansion()
                else:
                    self.word.globs = self.word.globs or c in "*?[{"
                    self.word.text += c
                    self.i += 1
        self.end_command()
        self.outer = len(self.done)
        for text in self.inner:
            self.done += Parser(text).run()
        return self.done


def has_name(text):
    return NAME in re.sub(r"[\"'\\\s]", "", text).lower()


def base(word):
    return word.text.rpartition("/")[2]


def braces(text):
    """The words that a{b,c} stands for."""
    m = re.search(r"\{([^{}]*,[^{}]*)\}", text)
    if not m:
        return [text]
    return [w for part in m.group(1).split(",") for w in braces(text[:m.start()] + part + text[m.end():])]


# ---------- git ----------

def check_setting(word, depth):
    """A setting that is passed or changed: NAME=VALUE, or the name alone."""
    for text in braces(word.text) if word.globs else [word.text]:
        name, _, value = text.partition("=")
        key = name.lower()
        if key == NAME or key == "include.path" or key.startswith("includeif."):
            raise Refuse("redirects git hooks")
        if "$" in key or HIDDEN in key:
            raise Refuse("changes a git setting whose name is not visible in the command")
        if key.startswith("alias.") and value:
            check_alias(value, depth)


def check_alias(value, depth):
    value = value.strip()
    if {"commit", "push"} & set(value.split()):
        # A later `git x -n` would look harmless.
        raise Refuse("hides a commit or a push behind a git alias")
    check(value[1:] if value.startswith("!") else "git " + value, depth + 1)


def skips_hooks(text):
    """git takes any beginning of a long option that is clear."""
    return len(text) > 5 and "--no-verify".startswith(text)


def check_commit(rest):
    value = False  # the next word belongs to the option before
    for word in rest:
        t = word.text
        if value:
            value = False
        elif t == "--":
            return
        elif skips_hooks(t):
            raise Refuse("skips git hooks")
        elif re.match(r"-[A-Za-z]", t):
            before, _, after = re.match(r"-([^mFCctSu]*)(.?)(.*)$", t, re.S).groups()
            if "n" in before:
                raise Refuse("`git commit -n` skips git hooks")
            value = t[1 + len(before):2 + len(before)] in tuple("mFCct") and not after
        elif t in ("--message", "--file", "--author", "--date", "--template", "--trailer"):
            value = True


def check_push(rest):
    for word in rest:
        t = word.text
        if (len(t) > 3 and "--force".startswith(t)) or re.match(r"-[a-zA-Z]*f", t) or re.match(r"\+\S", t):
            raise Refuse("force push other than --force-with-lease")


def check_config(rest, depth):
    """git config: refuse what changes the hooks folder, with the old options
    (--unset, --add) and the new subcommands (set, unset)."""
    reads, names, i = None, [], 0
    while i < len(rest):
        t = rest[i].text
        if t in ("-f", "--file", "--blob", "--type", "--default", "--comment", "--value", "--url"):
            i += 1
        elif t.startswith("-"):
            if t in ("-l", "--list") or t.startswith("--get"):
                reads = True
            elif t == "-e" or t.startswith("--e"):
                raise Refuse("opens the git settings in an editor")
            elif t.startswith(("--uns", "--a", "--rep", "--ren", "--rem")):
                reads = False
        else:
            names.append(rest[i])
        i += 1
    section = any("section" in w.text for w in rest)
    if names and names[0].text in ("get", "list", "set", "unset", "edit", "rename-section",
                                   "remove-section"):
        verb = names.pop(0).text
        if verb == "edit":
            raise Refuse("opens the git settings in an editor")
        reads = verb in ("get", "list")
    elif reads is None:
        # One word reads, but a{b,c} and $(...) can be more than one.
        reads = len(names) < 2 and not any(HIDDEN in w.text or (w.globs and "{" in w.text) for w in names)
    if reads or not names:
        return
    if section:
        if any("$" in w.text or HIDDEN in w.text or w.text.lower() == "core" for w in names):
            raise Refuse("redirects git hooks")
        return
    check_setting(names[0], depth)
    if names[0].text.lower().startswith("alias.") and len(names) > 1:
        if "$" in names[1].text or HIDDEN in names[1].text:
            raise Refuse("makes a git alias whose text is not visible in the command")
        check_alias(names[1].text, depth)


def own_folder(folder, command):
    """Whether --git-dir names this repository, where the hooks are in place."""
    folder = posixpath.normpath(folder)
    if folder == HIDDEN:
        return bool(re.search(r"\$\(git rev-parse --(absolute-git-dir|git-dir|git-common-dir)\)", command))
    return folder in (".git", "$PWD/.git", "${PWD}/.git", posixpath.join(REPO, ".git"))


def check_git(args, vars_, ours, depth, command):
    """args: the Words after `git`."""
    i, folder = 0, vars_.get("GIT_DIR")
    while i < len(args) and args[i].text.startswith("-"):
        opt = args[i].text
        if opt.startswith("--config-env"):
            raise Refuse("passes a git setting through the environment")
        if opt == "-c" and i + 1 < len(args):
            check_setting(args[i + 1], depth)
        elif opt.startswith("-c"):
            check_setting(Word(opt[2:]), depth)
        elif opt == "--git-dir" and i + 1 < len(args):
            folder = args[i + 1].text
        elif opt.startswith("--git-dir="):
            folder = opt.partition("=")[2]
        i += 2 if opt in ("-c", "-C", "--git-dir", "--work-tree", "--namespace") else 1
    if i >= len(args):
        return
    sub, rest = args[i].text, args[i + 1:]
    if sub in GIT_PLUMBING:
        raise Refuse(f"`git {sub}` goes around the git hooks")
    if sub in GIT_HOOKED and folder and not own_folder(folder, command):
        raise Refuse("names another git folder, which may lack the hooks")
    if sub in ("rm", "mv") and any(ours(w.text) for w in rest):
        raise Refuse("changes a git settings or hook file")
    if sub == "commit":
        check_commit(rest)
    if sub == "push":
        check_push(rest)
    if sub not in GIT_TEXT and any(skips_hooks(w.text) for w in rest):
        raise Refuse("skips git hooks")
    if sub == "config":
        check_config(rest, depth)
    elif sub not in GIT_TEXT and any(has_name(w.text) for w in rest):
        raise Refuse("redirects git hooks")


# ---------- the whole command ----------

def strip_wrappers(words, vars_):
    """(the words from the program on, whether `env -i` hides the environment).
    Assignments go into vars_."""
    words, cleared = list(words), False
    while words:
        t = words[0].text
        if re.match(r"\w+\+?=", t):
            if t.startswith("GIT_CONFIG"):
                raise Refuse("changes git settings through the environment")
            if has_name(t):
                raise Refuse("hides the name of the setting for git hooks in a variable")
            name, _, value = t.partition("=")
            vars_[name] = value
            words.pop(0)
        elif base(words[0]) == "env":
            words.pop(0)
            while words and words[0].text.startswith("-"):
                opt = words.pop(0).text
                split = re.match(r"-[a-zA-Z0]*?S(.*)$|--split-string(?:=(.*))?$", opt, re.S)
                if split:  # the whole command in one string
                    text = split[1] or split[2] or (words.pop(0).text if words else "")
                    words = [w for c in Parser(text).run() for w in c.words] + words
                    opt = opt.partition("S")[0] + "S"
                cleared = cleared or opt in ("-", "--ignore-environment") or \
                    bool(re.match(r"-[a-zA-Z]*i", opt))
                if opt in ("-u", "-C", "-P") and words:
                    words.pop(0)
        elif base(words[0]) in WRAPPERS:
            words.pop(0)
            while words and re.match(r"-|\d+(\.\d+)?[smhd]?$", words[0].text):
                words.pop(0)
        else:
            break
    return words, cleared


def glob_match(name, pattern):
    try:
        return fnmatch.fnmatch(name, pattern)
    except re.error:  # a range like [z-a], in the python of macOS
        return False


def edits_in_place(texts):
    return any(re.match(r"-[a-zA-Z]*i|--in-place", t) for t in texts)


def only_reads(words):
    """Whether a command only prints or stores its arguments and its input."""
    if not words:
        return True
    program, texts = base(words[0]), [w.text for w in words[1:]]
    if program == "xargs":
        i = 0
        while i < len(texts) and texts[i].startswith("-"):
            i += 2 if re.match(r"-[InPLsEdJRSa]$", texts[i]) else 1
        run = words[1 + i:]
        return bool(run) and (base(run[0]) in READERS or (base(run[0]) == "sed" and only_reads(run)))
    return (program in TEXT and not (program == "gh" and texts[:1] == ["alias"])) \
        or (program == "sed" and not edits_in_place(texts)) \
        or (program in ("awk", "gawk") and not re.search(r"system|getline|[|>]|^-f", "\n".join(texts), re.M))


def protected(path, in_git_dir):
    """Whether a path is one of git's settings or hook files."""
    for p in braces(path):
        p = re.sub(r"/+", "/", posixpath.normpath(p))
        if GIT_FILE.search(p) or (in_git_dir and re.match(r"config(\.worktree)?$", p)):
            return True
        if re.search(r"[*?\[]", p):
            parts = p.split("/")
            for name in GIT_FILES:
                want = name.split("/")
                if len(parts) >= len(want) and all(
                        glob_match(w, got) and (w[0] != "." or got[0] == ".")
                        for w, got in zip(want, parts[-len(want):])):
                    return True
    return False


def find_changes_git(texts):
    """Whether a `find` that deletes or runs something gets to git's settings
    or hook files. `-not -path './.git/*'` and `-path ./.git -prune -o` keep out."""
    def git(text):
        return bool(re.search(r"(^|/)\.git(hooks)?(/|$)", text))

    def reaches(folder):
        if "$" in folder or HIDDEN in folder:
            return True
        folder = posixpath.normpath(posixpath.join(REPO, os.path.expanduser(folder)))
        return (REPO + "/").startswith(folder.rstrip("/") + "/")

    def matches(test, pattern):
        """A pattern with * that takes in one of the files, from this folder."""
        if not here or not pattern.strip("*/."):
            return False
        if test.endswith("name") and "whole" not in test:
            return any(glob_match(f, pattern) for f in {posixpath.basename(f) for f in GIT_FILES if "hooks" in f}
                       | {".git"})
        return any(glob_match(start + f, pattern) for f in GIT_FILES for start in ("./", REPO + "/"))

    i = 0
    while i < len(texts) and (texts[i] in ("-H", "-L", "-P", "-E", "-X") or texts[i][:1] not in ("-", "(", "!")):
        i += 1
    folders = [t for t in texts[:i] if not t.startswith("-")]
    inside, here, named = any(map(git, folders)), any(map(reaches, folders or ["."])), False
    groups, group, negated = [], False, False  # negated: by a -not right before
    while i < len(texts):
        t, after = texts[i], "".join(texts[i + 1:i + 2])
        if t == "(":
            groups.append(group)
            group, negated = group != negated, False
        elif t == ")":
            group = groups.pop() if groups else False
        elif t in ("-not", "!"):
            negated = not negated
        elif t in ("-o", "-or", ","):
            named = named and bool(groups)
        elif re.match(r"-i?(path|wholename|name|regex)$", t):
            named = named or (group == negated and (git(after) or matches(t, after)))
            negated = False
            i += 1
        elif t == "-delete" or t.startswith(("-exec", "-ok")):
            if (inside or named) and (t == "-delete" or posixpath.basename(after) not in READERS):
                return True
        else:
            negated = False
        i += 1
    return False


def archiver_writes(program, texts):
    """The paths among the arguments of tar, zip or unzip that it may change."""
    if program == "unzip":
        return [] if any(re.match(r"-[a-zA-Z]*[lptvzZ]", t) for t in texts) else texts
    if program == "zip":
        moves = any(re.match(r"-[a-zA-Z]*[md]|--(move|delete)", t) for t in texts)
        return texts if moves else [t for t in texts if not t.startswith("-")][:1]
    modes = "".join(t for i, t in enumerate(texts)
                    if re.match(r"-[a-zA-Z]", t) or (i == 0 and not re.search("^-|/", t)))
    if "t" in modes or "--list" in texts:
        return []
    if re.search(r"[cru]", modes) or "--create" in texts:
        files = [t.partition("=")[2] for t in texts if t.startswith("--file=")]
        for i, t in enumerate(texts):
            m = re.match(r"-(?:[a-zA-Z]*?f|-file$)(.*)$" if t.startswith("-") else r"[a-zA-Z]*f[a-zA-Z]*()$", t)
            if m and (i == 0 or t.startswith("-")):
                files += [m[1]] if m[1] else texts[i + 1:i + 2]
        return texts if "--remove-files" in texts else files
    into = [after for t, after in zip(texts, texts[1:]) if t in ("-C", "--directory")]
    if into and into[-1].startswith("/") and not (into[-1].rstrip("/") + "/").startswith(REPO + "/"):
        return into
    return texts


def check_files(cmd, program, texts, ours):
    """Git's own settings and hook files may be read, not written."""
    why = "changes a git settings or hook file"
    if any(op == ">" and ours(w.text) for op, w in cmd.redirects):
        raise Refuse(why)
    if program in READERS or program in SHELLS or program == "git":
        return
    if program == "sed" and not edits_in_place(texts):
        return
    if program == "chmod" and any(re.match(r"[augo]*\+x$|7[0-7]{2}$", t) for t in texts):
        return
    if program == "find":
        if find_changes_git(texts):
            raise Refuse(why)
        return
    if re.match(r"(python|perl|ruby|node|osascript|php|awk|gawk)[\d.]*$", program):
        code = "\n".join([*texts, cmd.input])
        if program.startswith("python") and not STARTS.search(code) and not any(ours(t) for t in texts) \
                and not re.search(r"['\"][^'\"\s]*(\.git/+(\./)*config|\.gitconfig|\.githooks)[^'\"\s]*['\"]", code):
            return  # it names such a file only inside a longer text
        if re.search(r"\.git/+(\./)*config|\.gitconfig|\.githooks", code) and re.search(
                r"write|unlink|remove|rename|replace|truncate|copy|chmod|hookspath|['\"][aw]b?\+?['\"]|>", code, re.I):
            raise Refuse(why)
        return
    if program in ("tar", "bsdtar", "gtar", "zip", "unzip"):
        texts = archiver_writes(program, texts)
    paths = [t for t in texts if not t.startswith("-") or "=" in t]
    if program in COPIERS or program == "mv":
        into = paths[-1:] + [texts[i + 1] for i, t in enumerate(texts[:-1]) if t == "-t"]
        if any(posixpath.basename(posixpath.normpath(d)) == ".git" for d in into) and any(
                re.search(r"(^|/)config(\.worktree)?$", t) for t in paths):
            raise Refuse(why)
        if program in COPIERS:
            paths = into
    if any(ours(t) or ours(t.partition("=")[2]) for t in paths):
        raise Refuse(why)


def sets_hooks(text, depth):
    """Whether a line of the text would set the setting if it ran. Prose that
    names it is no command: one needs git, or a variable."""
    for line in text.replace("\\\n", " ").splitlines():
        if not has_name(line) or not re.search(
                r"\bgit\b(?!\w| hooks)|^\s*(export\s+)?\w+=|\$\{?\w+\}?[\"']?\s.*\bconfig\b", line):
            continue
        try:
            check(line, depth + 1)
        except (Refuse, Unclear):
            return True
    return False


def written(cmd):
    """The files that the output of a command goes to, through pipes too."""
    files = []
    for c in [cmd, *cmd.piped_into]:
        files += [w.text for op, w in c.redirects if op == ">"]
        if c.words and base(c.words[0]) == "tee":
            files += [w.text for w in c.words[1:] if not w.text.startswith("-")]
    return files


def store(files, sets, named_files):
    """A note may hold the setting, another file may not set it. named_files:
    the files written so far that hold its name, and whether they set it."""
    if sets and not all(NOTE.search(f) for f in files):
        raise Refuse("writes the setting for git hooks into a script")
    named_files.update((posixpath.normpath(f), sets) for f in files if not re.match(r"&?\d$|&?-$|/dev/", f))


def check_text(cmd, text, depth, named_files):
    """The setting in the text of echo, cat, grep and the like."""
    for c in cmd.piped_into:
        if not only_reads(c.words) and not edits_text_only(
                base(c.words[0]), [w.text for w in c.words[1:]], c.input):
            raise Refuse("feeds the setting for git hooks to another program")
    store(written(cmd), sets_hooks(text, depth), named_files)


def check_named(cmd, words, named_files):
    """A file written in this command that holds the name may be read, removed
    or copied, not run."""
    texts = [w.text for w in words]
    used = [f for f in map(posixpath.normpath, texts + [w.text for op, w in cmd.redirects if op == "<"])
            if f in named_files]
    program = base(words[0])
    if not used or program in ("rm", "unlink", "touch", "open", "git"):
        return
    if program not in ("cp", "mv") and not only_reads(words):
        raise Refuse("runs a file that sets git hooks")
    if any(not only_reads(c.words) for c in cmd.piped_into):
        raise Refuse("feeds the setting for git hooks to another program")
    store(texts[-1:] if program in ("cp", "mv") else written(cmd), any(named_files[f] for f in used), named_files)


def edits_text_only(program, texts, code):
    """Python whose whole code is in the command and that starts nothing, such
    as an edit of a note."""
    if not re.match(r"python[\d.]*$", program):
        return False
    inline = [t for t in texts if t not in ("-", "-B", "-I", "-u", "-c")]
    if inline and "-c" not in texts:
        return False  # a script file: what it does is not visible
    code = "\n".join(inline) + code  # check_files has looked for git's files in it
    return not STARTS.search(code) and not re.search(r"\.sh['\"]", code, re.I)


def check(command, depth=0):
    """Raises Refuse when the command goes around the git hooks."""
    if depth > 5:
        raise Refuse("runs shells inside shells")
    in_git_dir, vars_, named_files = False, {}, {}

    def known(text):
        return re.sub(r"\$(\w+)|\$\{(\w+)\}", lambda m: vars_.get(m[1] or m[2], m[0]), text)

    def ours(path):
        return protected(path, in_git_dir)

    for cmd in Parser(command).run():
        for word in cmd.words + [w for _, w in cmd.redirects]:
            word.text = known(word.text)
        words, cleared = strip_wrappers(cmd.words, vars_)
        program = base(words[0]) if words else ":"
        if words and words[0].text == ".":
            program = "."
        args = words[1:]
        texts = [w.text for w in args]

        if program in ("export", "declare", "typeset", "readonly", "local"):
            if any(t.startswith("GIT_CONFIG") for t in texts):
                raise Refuse("changes git settings through the environment")
            vars_.update(t.split("=", 1) for t in texts if re.match(r"\w+=", t))
        if program in ("cd", "pushd"):
            in_git_dir = bool(texts) and posixpath.basename(posixpath.normpath(texts[0])) == ".git"
        check_files(cmd, program, texts, ours)
        if words:
            check_named(cmd, words, named_files)
        # A shell that runs text from elsewhere in the command, where the name is.
        unseen = cmd.piped_from or any(HIDDEN in t for t in [*texts, cmd.input]) or any(
            w.output for w in [*args, *(w for _, w in cmd.redirects)])
        if words and (words[0].text.strip() == HIDDEN or (program in SHELLS and unseen)) and has_name(command):
            raise Refuse("runs text that names the setting for git hooks")

        if program == "git":
            if cleared:
                raise Refuse("hides the agent marker the git hooks use")
            check_git(args, vars_, ours, depth, command)
            if any(has_name(t) for t in texts):
                # What git prints can be a script: git log --format='...' | sh
                formats = [t.partition("=")[2] for t in texts if t.startswith(("--format=", "--pretty="))]
                check_text(cmd, "\n".join(formats), depth, named_files)
            continue
        if program in SHELLS:
            if cleared:
                raise Refuse("hides the agent marker the git hooks use")
            if program != "eval" and texts and re.search(r"\.(md|markdown|txt|rst|adoc|log)$", texts[0]):
                raise Refuse("runs a note as a script")
            for text in [" ".join(texts)] if program == "eval" else [*texts, cmd.input]:
                check(text, depth + 1)
            continue
        if not any(has_name(t) for t in [*texts, cmd.input]):
            continue
        if edits_text_only(program, texts, cmd.input):
            code = "\n".join([*texts, cmd.input])
            strings = [m[1] for m in re.findall(r"(['\"])(.*?)\1", code)]
            sets = any(sets_hooks(t, depth) for t in [code, *strings])
            store(written(cmd), sets, named_files)
            if sets:  # it may have written any file that it names
                named_files.update((posixpath.normpath(f), sets) for f in strings if f)
            continue
        if not only_reads(words) and not (
                program == "find" and not any(t.startswith(("-exec", "-ok")) for t in texts)):
            raise Refuse("redirects git hooks")
        check_text(cmd, " ".join(texts) + "\n" + cmd.input, depth, named_files)


# ---------- waiting ----------

WAIT = """Blocked: this loop looks for a program by its command line, and the shell that runs the loop has the same \
text in its own. Two such loops keep each other running for ever. Start the program with run_in_background and end \
your turn: you are resumed when it finishes. Inside one command, wait for its process id: \
`while kill -0 PID 2>/dev/null; do sleep 5; done`."""


def finds(program, args, text):
    """Whether the pattern of a pgrep, grep or awk matches the text."""
    flags = re.I if any(re.match(r"-[a-zA-Z]*i", a) for a in args) else 0
    if program in ("awk", "gawk"):
        patterns = [m for a in args for m in re.findall(r"/((?:[^/\\]|\\.)+)/", a)]
        if not patterns:
            return False  # it compares fields, such as the process id
    else:
        args = [b for a, b in zip(["", *args], args) if not re.match(r"-[mABC]$", a)]  # a number
        after_e = [b for a, b in zip(args, args[1:]) if a in ("-e", "--regexp")]
        patterns = after_e or [a for a in args if not a.startswith("-")][-1 if program in ("pgrep", "pkill") else 0:][:1]
    for p in patterns:
        if "$" in p[:-1] or HIDDEN in p:
            return True  # not known
        if program == "fgrep" or any(re.match(r"-[a-zA-Z]*F", a) for a in args):
            p = re.escape(p)
        elif program == "grep" and not any(re.match(r"-[a-zA-Z]*[EP]", a) for a in args):
            p = p.replace("\\|", "|")
        try:
            if re.search(p, f" {text} ", flags):
                return True
        except re.error:
            return True
    return False


def looks_by_name(cmd, text):
    """Whether a pgrep -f, or a ps into grep, finds the shell that runs `text`:
    [s]pam does not find itself."""
    words, _ = strip_wrappers(cmd.words, {})
    program, args = base(words[0]) if words else "", [w.text for w in words[1:]]
    if program in ("pgrep", "pkill"):
        return any(re.match(r"-[a-zA-Z]*f|--full$", a) for a in args) and finds(program, args, text)
    if program != "ps" or any(re.match(r"-[^oOp]*p", a) or (
            re.match(r"\d+$|\$", a) and not re.match(r"-[a-zA-Z]*[uUGgtoO]$", before))
            for before, a in zip(["", *args], args)):
        return False  # with -p or a process id it lists that one
    searches = [(base(c.words[0]), [w.text for w in c.words[1:]]) for c in cmd.piped_into if c.words]
    searches = [(p, a) for p, a in searches if p in ("grep", "egrep", "fgrep", "rg", "awk", "gawk")]
    # Every search must let the line through; `grep -v grep` drops it.
    return bool(searches) and all(
        finds(p, a, text) != (p not in ("awk", "gawk") and any(re.match(r"-[a-zA-Z]*v", t) for t in a))
        for p, a in searches)


def starts_loop(cmd):
    """"waits" for while and until, "ends" for a loop that comes to an end by
    itself (for, while read), None for no loop."""
    texts = [w.text for w in cmd.words]
    for i, t in enumerate(texts):
        if t in ("while", "until"):
            rest = [r for r in texts[i + 1:] if not re.match(r"\w+=", r)]
            return "ends" if rest[:1] == ["read"] else "waits"
        if t in ("for", "select"):
            return "ends"
        if t not in WRAPPERS:
            break
    return None


def waits_by_name(command, text=None, depth=0):
    """Whether a while or until loop looks for a program by its command line.
    text: the whole command, as ps shows it."""
    text = text or command
    if depth > 5 or not re.search(r"\b(while|until)\b", command) or not re.search(r"\b(pgrep|pkill|ps)\b", command):
        return False
    parser, loops = Parser(command), []
    commands = parser.run()
    for cmd in commands[:parser.outer]:
        if starts_loop(cmd):
            loops.append(starts_loop(cmd))
        elif cmd.words and cmd.words[0].text == "done" and loops:
            loops.pop()
        if "waits" in loops and any(looks_by_name(c, text) for c in [
                cmd, *(c for inner in cmd.inner for c in Parser(inner).run())]):
            return True
        words, _ = strip_wrappers(cmd.words, {})
        scripts = [*(w.text for w in words[1:]), cmd.input] if words and base(words[0]) in SHELLS else []
        if any(waits_by_name(t, text, depth + 1) for t in [*scripts, *cmd.inner]):
            return True
    return False


def verdict(command):
    """The reason to refuse the command, or None."""
    try:
        check(command)
    except Refuse as e:
        return str(e)
    except (Unclear, RecursionError):
        if has_name(command) or "GIT_CONFIG" in command:
            return "names the setting for git hooks in a command that is not clear"
    return None


if __name__ == "__main__":
    command = sys.stdin.read()
    why = verdict(command)
    if why:
        print(why)
        sys.exit(1)
    try:
        waits = waits_by_name(command)
    except (Refuse, Unclear, RecursionError):
        waits = False
    if waits:
        print(WAIT)
        sys.exit(3)
