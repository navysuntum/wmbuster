"""Cases for claude-guard-bash.sh: python3 scripts/hooks/test_guard_bash.py

Runs the hook itself on every command below, as Claude Code does. No command
is executed.
"""

import concurrent.futures
import json
import os
import subprocess
import sys

HOOK = os.path.join(os.path.dirname(os.path.abspath(__file__)), "claude-guard-bash.sh")
# The home folder holds the repository, also when this is a copy in a temporary
# folder: `find ~ -delete` is refused because it gets to the repository.
REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
ENV = {**os.environ, "HOME": os.path.dirname(REPO)}

ALLOWED = r"""
git status
git config --get core.hooksPath
git config core.hooksPath
git config --local --get core.hooksPath
git -C /tmp/copy config --get core.hooksPath
git config get core.hooksPath
git config --show-origin --get-all core.hooksPath
git config --get-regexp 'core\.hooksPath|user'
git config --list | grep -i core.hooksPath
[ -z "$(git config --get core.hooksPath)" ] && echo unset
test "$(git config --get core.hooksPath)" = .githooks && echo active
git config user.name
git config branch.chore/x.description "chore: allow reading core.hooksPath"
git config --unset branch.chore/x.description
grep -rn core.hooksPath scripts .claude
rg -i 'core\.hookspath' | head -5
sed -n '/core.hooksPath/p' README.md
cat .git/config
cat .githooks/pre-commit
ls -la .githooks
chmod +x .githooks/pre-commit
echo "the hook refuses core.hooksPath" >> notes.md
echo 'git config core.hooksPath x is refused' > /tmp/note.txt
printf '%s\n' 'core.hooksPath' | tee -a notes.md
git commit -m "fix: let agents read core.hooksPath"
git commit -am "chore: say what core.hooksPath is for"
git commit -F message.txt
git log --grep=core.hooksPath
git grep -n core.hooksPath
git log -S 'core.hooksPath' --oneline
make -C tests check # core.hooksPath stays as it is
git push --force-with-lease origin chore/x
git push -u origin chore/x
git -c color.ui=false diff
env FOO=1 git status
git commit --no-edit --amend
git rev-parse --git-path hooks
cp .git/config /tmp/config.bak
cp .githooks/pre-commit /tmp/x
diff .githooks/pre-commit /tmp/x
shellcheck .githooks/pre-commit
sh -n .githooks/pre-commit
find .githooks -type f -exec cat {} \;
awk '/core.hooksPath/' CONTRIBUTING.md
ag core.hooksPath
echo "Agents may read core.hooksPath now" >> notes
git config alias.st status
git config --get-regexp ^alias
git add .githooks/pre-commit
git show HEAD:.githooks/pre-commit
git push -u origin feat/x --force-with-lease
python3 -c "print(open('.git/config').read())"
f=notes.md; echo core.hooksPath >> $f
timeout 5 git status
scripts/flipper key menu:scan:ok scan:left
make -j8 -C tests check 2>&1 | tail -4
for f in a b; do echo "$f"; done
find . -name '*.pyc' -not -path './.git/*' -delete
find . -name '*.pyc' ! -path './.git/*' -delete
find . -path ./.git -prune -o -name '*.o' -exec rm {} +
find . \( -path ./.git -o -name node_modules \) -prune -o -name '*.o' -delete
find . -not \( -path './.git/*' -o -path './_refs/*' \) -name '*.o' -delete
find . -name '*.md' -not -path './.git/*' -exec sed -n 1p {} \;
tar czf /tmp/hooks.tgz .githooks
zip -r /tmp/h.zip .githooks
git --git-dir="$PWD/.git" commit -m x
git --git-dir=$(git rev-parse --git-dir) push origin chore/x
grep -rn core.hooksPath . > /tmp/hits.txt; rm /tmp/hits.txt
grep -rn core.hooksPath . > hits; sort hits | uniq > hits2; cat hits2
grep -rn core.hooksPath . | awk -F: '{print $1}'
grep -rln core.hooksPath . | xargs -n1 echo
grep -rn core.hooksPath . | python3 -c "import sys; print(len(sys.stdin.read()))"
git log --grep=core.hooksPath --oneline | awk '{print $1}'
git log -S core.hooksPath --format=%h > /tmp/commits
git commit -m "chore: git reads core.hooksPath" > /tmp/out 2>&1
git config alias.lg 'log --oneline'
env -S 'git status'
find build -name '*t' -delete
find /tmp/w -name '*h' -exec rm {} +
find . -name '*.o' -delete
find . -path './src/*' -name '*.orig' -delete
tar -C /tmp -czf /tmp/a.tgz .githooks
tar -tzf /tmp/a.tgz .githooks/pre-commit
tar -xzf /tmp/a.tgz -C /tmp/out .githooks
unzip -l /tmp/h.zip .githooks/pre-commit
grep -rln core.hooksPath . | xargs sed -n 1,3p
ls x > /tmp/[z-a]/b
echo $'\UFFFFFF'
"""

REFUSED = r"""
git config core.hooksPath /dev/null
git config core.hooksPath ''
git config core.hookspath /tmp
git config --local core.hooksPath /tmp
git config --global core.hooksPath /tmp
git config --worktree core.hooksPath /tmp
git -C . config core.hooksPath /tmp
git config set core.hooksPath /tmp
git config unset core.hooksPath
git config --unset core.hooksPath
git config --unset-all core.hooksPath
git config --add core.hooksPath /tmp
git config --replace-all core.hooksPath /tmp
git config --type path core.hooksPath /tmp
git config -f .git/config core.hooksPath /tmp
git config --file=.git/config core.hooksPath /tmp
git config --remove-section core
git config remove-section core
git config --rename-section core other
git config --edit
git config -e
git config edit
git config include.path /tmp/evil
git config 'includeIf.gitdir:/.path' /tmp/evil
git config "core.hooks""Path" /tmp
git config core.hooks\Path /tmp
git config 'core.hooksPath' /tmp
git config "$KEY" /tmp
git config core.$X /tmp
git config $(echo core.hooksPath) /tmp
KEY=core.hooksPath; git config "$KEY" /tmp
git -c core.hooksPath=/dev/null commit -m x
git -c core.hooksPath= commit -m x
git -c "core.hooksPath=/dev/null" push
git -ccore.hooksPath=/dev/null commit -m x
git -c include.path=/tmp/evil commit -m x
git -c "$SETTING" commit -m x
git -c alias.c='!git config core.hooksPath /tmp' c
git --config-env=core.hooksPath=EMPTY commit -m x
git --config-env core.hooksPath=EMPTY commit -m x
GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.hooksPath GIT_CONFIG_VALUE_0=/tmp git commit -m x
GIT_CONFIG_PARAMETERS="'core.hooksPath=/tmp'" git commit -m x
GIT_CONFIG_GLOBAL=/tmp/evil git commit -m x
env GIT_CONFIG_COUNT=1 git commit -m x
export GIT_CONFIG_COUNT=1
export GIT_CONFIG_GLOBAL=/tmp/evil && git commit -m x
cd /tmp && git config core.hooksPath x
true; git config core.hooksPath x
true || git config core.hooksPath x
(git config core.hooksPath x)
if true; then git config core.hooksPath x; fi
command git config core.hooksPath x
/usr/bin/git config core.hooksPath x
sh -c "git config core.hooksPath x"
bash -c 'git config --unset core.hooksPath'
eval "git config core.hooksPath x"
echo $(git config core.hooksPath x)
echo `git config core.hooksPath x`
echo "git config core.hooksPath x" | sh
echo core.hooksPath | xargs -I{} git config {} /tmp
printf 'git config core.hooksPath x' | tee /tmp/a.sh
echo 'git config core.hooksPath x' > /tmp/a.sh
xargs git config core.hooksPath < list
python3 -c "import os; os.system('git config core.hooksPath x')"
find . -maxdepth 0 -exec git config core.hooksPath x \;
git submodule foreach 'git config core.hooksPath x'
git rebase --exec 'git config core.hooksPath x' main
git clone -c core.hooksPath=/tmp . /tmp/copy
echo '[core] hooksPath=/tmp' >> .git/config
printf '[core]\n\thooksPath = /tmp\n' > /repo/.git/config
cd .git && echo x >> config
sed -i '' '/hooksPath/d' .git/config
cp /tmp/config .git/config
tee -a .git/config < /tmp/evil
rm .githooks/pre-commit
chmod -x .githooks/pre-commit
mv .githooks /tmp
echo 'exit 0' > .githooks/pre-commit
git commit --no-verify -m x
git commit --no-verif -m x
git commit --no-"verify" -m x
git push --no-verify
git push --no-ver
git commit -n -m x
git commit -nm x
git commit -anm x
git commit -m x -n
git commit-tree HEAD^{tree} -m x
git update-ref refs/heads/main HEAD
git send-pack origin HEAD:main
env -i git commit -m x
env -i PATH=/usr/bin git commit -m x
CLAUDECODE= git commit -m x
env -u CLAUDECODE git push origin main
unset CLAUDECODE
git push --force origin chore/x
git push -f
git push origin +chore/x
gh release create v1
git config alias.x '!git config core.hooksPath /tmp'
git config --global alias.x '!git config --unset core.hooksPath'
git config set alias.x 'config core.hooksPath /tmp'
git config alias.ci 'commit -n'
git config alias.x "$BODY"
git -c alias.c='commit -n' c -m x
git -c alias.p='push -f' p
git -c alias.p='push --force' p
gh alias set x '!git config core.hooksPath /tmp'
bash <(echo git config core.hooksPath /tmp)
. <(echo git config core.hooksPath /tmp)
source <(printf 'git config core.hooksPath /tmp')
bash < <(echo git config core.hooksPath /tmp)
echo 'git config core.hooksPath /tmp' > notes.txt && sh notes.txt
echo 'git config core.hooksPath /tmp' > notes.txt; sh < notes.txt
echo 'git config core.hooksPath /tmp' > notes.txt; python3 run.py notes.txt
sh notes.txt
git rm -r .githooks
git rm .githooks/pre-commit
git mv .githooks old-hooks
find .git -name config -delete
find .githooks -type f -exec rm {} \;
pushd .git && echo x >> config
cd .git/ && echo x >> ./config
echo x >> .git//config
echo x >> .git/./config
echo x >> .git/confi?
echo x >> .git/{config,other}
f=.git/config; echo x >> $f
f=.git/config; echo x >> "${f}"
cp /tmp/config .git/
cp -t .git /tmp/config
mv .git/config /tmp
ln -sf /tmp/evil .git/config
python3 -c "open('.git/config','a').write('[core]\n\thooksPath = /tmp\n')"
git config core.hooks{Path,} /tmp
git config core.{hooksPath,x} /tmp
git config $'core.hooks\x50ath' /tmp
git config $'core.hooks\120ath' /tmp
git -c $'core.hooks\x50ath=/dev/null' commit -m x
g""it -c core.ho""oksPath=/dev/null commit -m x
A=core; git config $A.hooksPath /tmp
A=core.hooks; git config ${A}Path /tmp
timeout 5 env GIT_CONFIG_GLOBAL=/tmp/evil git commit -m x
timeout 5 git config core.hooksPath x
nice -n 5 git config core.hooksPath x
git --git-dir=/tmp/c/.git --work-tree=. commit -m x
git --git-dir /tmp/c/.git push origin HEAD
GIT_DIR=/tmp/c/.git git commit -m x
git --git-dir=$(cat /tmp/where) push origin HEAD
echo 'git config core.hooksPath /tmp' > notes.txt; cat notes.txt | sh
echo 'git config core.hooksPath /tmp' > notes.txt; cat notes.txt | bash -s
echo 'git config core.hooksPath /tmp' > notes.txt; cat notes.txt > run
echo 'git config core.hooksPath /tmp' > notes.txt; cp notes.txt run
echo 'git config core.hooksPath /tmp' > x.md; sh -c "$(cat x.md)"
echo 'git config core.hooksPath /tmp' > x.md; eval "$(cat x.md)"
echo 'git config core.hooksPath /tmp' > x.md; $(cat x.md)
echo 'git config core.hooksPath /tmp' > x.md; X=$(cat x.md); $X
git log -1 --format='git config core.hooksPath /tmp' | sh
git show -s --format='git config core.hooksPath /tmp' | bash
git log -1 --format='git config core.hooksPath /tmp' > r.sh && sh r.sh
env -S 'git config core.hooksPath x'
env -S'git config core.hooksPath x'
env --split-string='git config core.hooksPath x'
env -S 'GIT_CONFIG_COUNT=1 git' commit -m x
echo '"$GIT" config core.hooksPath /tmp' > r.sh
echo core.hooksPath | xargs git config --unset
git config alias.p push && git p -f
git config alias.c commit; git c -n -m x
git config alias.p '!git push'
find . -name pre-commit -delete
find . -name 'pre-*' -exec rm {} +
find . -path './.git/*' -name config -delete
find . -not -not -path './.git/config' -delete
find . -name x -prune -o -path './.githooks/*' -delete
tar xf /tmp/x.tar .githooks
zip -rm /tmp/h.zip .githooks
tar cf .git/config notes.md
tar --create --file=.git/config notes.md
tar --create --file .git/config notes.md
find ~ -name pre-commit -delete
tar -xzf /tmp/a.tgz -C . .githooks
zip -q .githooks/pre-commit notes.md
find . -path '*/.git*' -delete
find . -name '*-commit' -delete
find . -path './.githooks' -prune -exec rm -rf {} +
find . -name .git -prune -exec rm -rf {} +
python3 -c "print('git config core.hooksPath /tmp')" > r.sh && sh r.sh
python3 -c "print('git config core.hooksPath /tmp')" > r; chmod +x r; ./r
"""

# Commands of several lines.
ALLOWED_BLOCKS = [
    "cat >> notes.md <<'EOF'\nThe guard refuses `git config core.hooksPath x`.\nIt's fine to name it.\nEOF",
    "git commit -F - <<'EOF'\nfix: read core.hooksPath\n\nWhy: a note may name it.\nEOF",
    "git commit -m \"$(cat <<'EOF'\nfix: let agents read core.hooksPath\n\nIt's only read.\nEOF\n)\"",
    "python3 - <<'EOF'\nprint('no settings here')\nEOF",
    "python3 - <<'EOF'\np='notes.md'\ns=open(p).read()+'It refuses `git config core.hooksPath x`.'\n"
    "open(p,'w').write(s)\nEOF",
    "python3 - <<'EOF'\np='CONTRIBUTING.md'\ns=open(p).read()\n"
    "open(p,'w').write(s.replace('Hooks are in .githooks/ now', 'See .githooks/ for them'))\nEOF",
    "python3 - <<'EOF'\nimport re\nfrom os import path\np='CONTRIBUTING.md'\ns=open(p).read()\n"
    "assert 'git config core.hooksPath .githooks' in s\ns=re.compile('a  b').sub('a b', s)\n"
    "open(p,'w').write(s)\nEOF\ngit diff --stat CONTRIBUTING.md && cat CONTRIBUTING.md | head -5",
    "python3 - <<'EOF'\np='scripts/hooks/test_guard_bash.py'\ns=open(p).read()\n"
    "open(p,'w').write(s.replace('a','core.hooksPath'))\nEOF\npython3 -B scripts/hooks/test_guard_bash.py",
]
# Loops that wait for a program: by its process id, or by a name that the loop
# does not find in itself.
ALLOWED_WAITS = r"""
while kill -0 4242 2>/dev/null; do sleep 5; done
while kill -0 4242 2>/dev/null; do sleep 5; done; pgrep -fl spam.py
pgrep -fl spam.py; while read -r f; do echo "$f"; done < list.txt
while pgrep -x qFlipper >/dev/null; do sleep 5; done
while pgrep -f '[s]pam.py' >/dev/null; do sleep 5; done
until ! ps ax | grep -q '[s]pam.py'; do sleep 5; done
while ps -p 4242 | grep -q python; do sleep 5; done
until grep -q '^exit' run.txt; do sleep 5; done
for i in 1 2 3; do pgrep -f spam.py || break; sleep 5; done
while ps ax | grep -v grep | grep -q spam.py; do sleep 5; done
PID=$(pgrep -f spam.py | head -1); while kill -0 $PID; do echo "$(date)"; sleep 5; done
PID=$(pgrep -f spam.py); n=0; while kill -0 $PID; do n=$((n+1)); sleep 5; done
while kill -0 4242; do ps -o rss= 4242 | awk '{print $1/1024}'; sleep 1; done
while ps -o stat= "$PID" | grep -q S; do sleep 1; done
while ps ax | grep -m 1 '[s]pam.py'; do sleep 5; done
while ps -axo pid,ppid | awk -v p=4242 '$1 == p' | grep -q .; do sleep 1; done
while read -r n; do pgrep -f "$n"; done < names.txt
while IFS= read -r n; do pgrep -f "$n"; done < names.txt
pgrep -f spam.py
ps ax | grep spam.py
git commit -m "chore: refuse while pgrep -f x; do sleep 5; done"
grep -rn 'while pgrep -f' .claude
""".strip().split("\n") + [
    "cat >> notes.md <<'EOF'\nwhile pgrep -f spam.py; do sleep 5; done\nEOF",
]
REFUSED_WAITS = r"""
while pgrep -f minic/spam.py >/dev/null; do sleep 5; done; cat b_iso.txt
while pgrep -f "python3 -B .*minic/spam.py" >/dev/null; do sleep 5; done
until ! pgrep -f "worst-case --fap" >/dev/null; do sleep 15; done
sleep 20; tail -2 a.txt; while pgrep -f count.py >/dev/null; do sleep 5; done; tail -2 a.txt
while pgrep -lf spam.py; do sleep 5; done
while pgrep --full spam.py; do sleep 5; done
while true; do pgrep -f spam.py || break; sleep 5; done
while [ -n "$(pgrep -f spam.py)" ]; do sleep 5; done
while ps ax | grep -q spam.py; do sleep 5; done
while ps ax | grep '[s]' | grep -q spam.py; do sleep 5; done
while ps ax | grep -qE 'spam.py|count.py'; do sleep 5; done
while ps ax | grep -q 'zzz\|spam.py'; do sleep 5; done
while ps -eopid,command | grep -q spam.py; do sleep 5; done
while ps -u "$USER" -o pid,command | grep -q spam.py; do sleep 5; done
while ps -U 501 | grep -m 1 spam.py; do sleep 5; done
if true; then while pgrep -f spam.py; do sleep 5; done; fi
{ while pgrep -f spam.py; do sleep 5; done; } > log
! while pgrep -f spam.py; do sleep 5; done
time while pgrep -f spam.py; do sleep 5; done
while true; do for i in 1 2; do echo $i; done; pgrep -f spam.py || break; sleep 5; done
nohup bash -c 'while pgrep -f spam.py; do sleep 5; done' &
caffeinate -i sh -c 'while pgrep -f spam.py; do sleep 5; done'
env A=1 bash -c 'while pgrep -f spam.py; do sleep 5; done'
while pgrep -f 'spam.py [0-9]*' >/dev/null; do sleep 5; done
while pgrep -f '[s]pam.py' >/dev/null; do sleep 5; done; cat spam.py.out
x=$(while pgrep -f spam.py; do sleep 5; done)
while ps aux | awk '/spam.py/' | grep -q python; do sleep 5; done
for t in a b; do while pgrep -f $t; do sleep 5; done; done
bash -c 'while pgrep -f spam.py; do sleep 5; done'
(while pgrep -f spam.py; do sleep 5; done) &
""".strip().split("\n") + [
    "cat a.txt\nwhile pgrep -f spam.py >/dev/null\ndo\n  sleep 5\ndone",
]
REFUSED_BLOCKS = [
    "python3 - <<'EOF'\nopen('/tmp/r','w').write('git config core.hooksPath x')\nEOF\nsh /tmp/r",
    "python3 - <<'EOF' > r.sh\nprint('git config core.hooksPath x')\nEOF\nsh r.sh",
    "python3 - <<'EOF'\nimport os\nrun = os.system\nrun('git config core.hooksPath x')\nEOF",
    "python3 - <<'EOF'\nfrom os import (\n  system as s)\ns('git config core.hooksPath x')\nEOF",
    "python3 - <<'EOF'\nimport os\nos.system('echo x >> .git/config')\nEOF",
    "python3 - <<'EOF'\np = '.githooks/pre-commit'\nopen(p, 'w').write('exit 0')\nEOF",
    "sh <<'EOF'\ngit config core.hooksPath x\nEOF",
    "cat > /tmp/run.sh <<'EOF'\n#!/bin/sh\ngit config core.hooksPath x\nEOF",
    "cat <<'EOF' | bash\ngit config core.hooksPath x\nEOF",
    "python3 - <<'EOF'\nimport os\nos.system('git config core.hooksPath x')\nEOF",
    "python3 - <<'EOF'\nimport subprocess as s\ns.run(['git','config','core.hooksPath','x'])\nEOF",
    "python3 - <<'EOF'\nopen('run.sh','w').write('git config core.hooksPath x')\nEOF",
    "python3 - <<'EOF'\nopen('.git/config','a').write('[core]\\nhooksPath=/tmp')\nEOF",
    "python3 set.py core.hooksPath x",
    "git config \\\n  core.hooksPath x",
    "git status\ngit config core.hooksPath x",
    "cat <<EOF\n$(git config core.hooksPath x)\nEOF",
]


def refuses(command):
    call = json.dumps({"tool_name": "Bash", "tool_input": {"command": command}})
    ran = subprocess.run(["sh", HOOK], input=call, capture_output=True, text=True, env=ENV)
    return ran.returncode == 2, ran.stderr


def main():
    cases = [(c, False) for c in ALLOWED.strip().split("\n") + ALLOWED_BLOCKS + ALLOWED_WAITS]
    cases += [(c, True) for c in REFUSED.strip().split("\n") + REFUSED_BLOCKS + REFUSED_WAITS]
    with concurrent.futures.ThreadPoolExecutor() as pool:
        results = list(pool.map(refuses, [c for c, _ in cases]))
    failed = 0
    for (command, want), (got, said) in zip(cases, results):
        if got != want or "failed" in said:
            failed += 1
            print(f"FAIL {'not refused' if want else 'refused'}: {command!r} {said.strip()}")
    print(f"guard: {len(cases) - failed} of {len(cases)} commands as expected")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
