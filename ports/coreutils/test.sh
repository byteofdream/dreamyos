#!/bin/sh
# Run in the guest as root with sh /usr/share/coreutils/test.sh.
set -eu
export PATH=/bin:/usr/bin LC_ALL=C TZ=UTC
cd /
check() {
    expected=$1
    shift
    actual=$("$@") || { echo "FAILED to run $*" >&2; exit 1; }
    case "$actual" in
        *"$expected"*) ;;
        *) echo "FAILED $* (expected '$expected', got '$actual')" >&2; exit 1 ;;
    esac
}
check 'ls (GNU coreutils) 9.5' ls --version
check 'os-release' ls -l /etc
check 'dreamyOS' cat /etc/os-release
check 'dreamyOS' uname -s
check 'UTC' date -u
check '/' /bin/pwd
check 'ready' /bin/echo ready
check 'PATH=/bin:/usr/bin' env
check 'ok' env echo ok
check 'root' whoami
check 'uid=0(root)' id
check 'NAME=dreamyOS' head -n1 /etc/os-release
check 'PRETTY_NAME' tail -n1 /etc/os-release
check 'coreutils' readlink /bin/ls
check '/bin/coreutils' realpath /bin/ls
check '/etc/passwd' stat /etc/passwd
check '/etc' du -s /etc
check '/dev/md0' df /
check '/etc/passwd' sha256sum /etc/passwd
check '/etc/passwd' sha512sum /etc/passwd
check 'ok' sh -c '/bin/echo ok | fmt'
check '3' sh -c 'seq 3 | sort -rn | head -n1'
check '2' sh -c 'seq 6 | tail -n2 | wc -l'
check 'ABC' sh -c '/bin/echo abc | tee /dev/null | tr a-z A-Z'
cp /etc/motd /dev/null
sleep 0.01
echo 'GNU Coreutils 9.5 commands and pipelines passed'

work=$(mktemp -d /tmp/coreutils-XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT
mkdir -p "$work/a/b"
cd "$work/a/b"
touch input
echo abc > input
echo def >> input
cp -p input copied
mv copied renamed
chmod 640 renamed
chown 0:0 renamed
check '640' stat -c %a renamed
touch -d @946684800 renamed
touch -a -d @946684799 renamed
check '946684799 946684800' stat -c '%X %Y' renamed
ln -s renamed alias
check 'renamed' readlink alias
check 'def' cat alias
truncate -s 3 renamed
check '3' stat -c %s renamed
seq 9 | sort -nr > sorted
check '9' head -n1 sorted
rm alias renamed sorted input
cd "$work"
rmdir a/b a
cd /
rmdir "$work"
trap - EXIT
echo 'GNU Coreutils writable /tmp passed'
