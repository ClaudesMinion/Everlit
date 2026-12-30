#!/usr/bin/env bash
# In the container: a small Python for the engine's scripts, which use only its own library:  python.sh OUT   (OUT must not exist yet)
set -euo pipefail
o=$1; mkdir "$o" "$o/bin" "$o/lib" "$o/lib/python3.10"
cp /usr/bin/python3.10 "$o/bin/python3"
skip=$(printf -- '--exclude=./%s ' test idlelib lib2to3 ensurepip distutils tkinter turtledemo pydoc_data unittest venv 'config-3.10*' 'sitecustomize.py' curses dbm sqlite3 wsgiref asyncio xmlrpc turtle.py)
tar -C /usr/lib/python3.10 -ch $skip --exclude=__pycache__ --exclude='_ssl*' --exclude='_sqlite3*' --exclude='_curses*' --exclude='_dbm*' --exclude='_test*' --exclude='readline*' --exclude='_asyncio*' . | tar -C "$o/lib/python3.10" -x
cp -L /lib/x86_64-linux-gnu/libz.so.1 /lib/x86_64-linux-gnu/libexpat.so.1 "$o/lib/"
patchelf --set-rpath '$ORIGIN/../lib' "$o/bin/python3"; for f in "$o"/lib/python3.10/lib-dynload/*.so; do patchelf --set-rpath '$ORIGIN/../..' "$f"; done
cp /usr/share/doc/python3.10-minimal/copyright "$o/LICENSE"
