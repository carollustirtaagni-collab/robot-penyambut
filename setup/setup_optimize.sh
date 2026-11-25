#!/bin/bash
# Jetson one-time tuning: apt upgrade, pip3 + jtop, 4 GB swapfile. Idempotent; safe to re-run.
# Run detached so a dropped SSH can't kill it:
#   sudo systemd-run --unit=jetson-setup bash /home/r2c/setup_optimize.sh
# Watch: journalctl -u jetson-setup -f
set -e
export DEBIAN_FRONTEND=noninteractive
KEEP_CONF="-o Dpkg::Options::=--force-confdef -o Dpkg::Options::=--force-confold"

echo ">> apt update/upgrade"
apt-get update
apt-get -y $KEEP_CONF upgrade

echo ">> pip3 + jetson-stats (jtop)"
apt-get -y $KEEP_CONF install python3-pip
pip3 install -U jetson-stats

if ! grep -q '^/swapfile' /etc/fstab; then
    echo ">> 4 GB swapfile"
    [ -f /swapfile ] || fallocate -l 4G /swapfile
    chmod 600 /swapfile
    mkswap /swapfile
    swapon /swapfile
    echo '/swapfile none swap sw 0 0' >> /etc/fstab
fi

swapon --show
echo "SELESAI"
