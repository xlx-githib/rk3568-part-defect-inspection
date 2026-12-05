#!/bin/sh
# Install an SSH public key for root so that password-less login works,
# which is what VS Code Remote-SSH expects.
set -x

KEY='__PUBKEY__'

mkdir -p /root/.ssh
chmod 700 /root/.ssh
touch /root/.ssh/authorized_keys

# Drop any previous copy of this key, then append.
grep -v -F "$KEY" /root/.ssh/authorized_keys > /tmp/ak.$$ 2>/dev/null
mv /tmp/ak.$$ /root/.ssh/authorized_keys
echo "$KEY" >> /root/.ssh/authorized_keys
chmod 600 /root/.ssh/authorized_keys

echo "=== authorized_keys ==="
cat /root/.ssh/authorized_keys

echo "=== sshd_config (auth related) ==="
grep -E '^(PubkeyAuthentication|PasswordAuthentication|PermitRootLogin|AuthorizedKeysFile)' /etc/ssh/sshd_config

echo "=== sshd processes ==="
ps | grep sshd | grep -v grep

echo "=== DONE ==="