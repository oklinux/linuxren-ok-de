#!/bin/sh
# Slackware post-install script for ok-de (runs with cwd at the target root).
( cd usr/bin ; rm -rf ok-de-session )
( cd usr/bin ; ln -sf /usr/lib/ok-de/bin/ok-de-session ok-de-session )
( cd usr/bin ; rm -rf ok-de-start )
( cd usr/bin ; ln -sf /usr/lib/ok-de/bin/ok-de-start ok-de-start )
( cd usr/bin ; rm -rf ok-de-autostart )
( cd usr/bin ; ln -sf /usr/lib/ok-de/bin/ok-de-autostart ok-de-autostart )

# Enable runlevel 4 graphical autostart by default on installed systems.
if [ -x usr/lib/ok-de/bin/ok-de-autostart ] && [ -f etc/inittab ]; then
  OKDE_ROOT="$(pwd)" sh usr/lib/ok-de/bin/ok-de-autostart enable || true
fi
