#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# Host test of the Q20 IMS service (devices/classic/android/ims-service): manifest, module,
# source rules and the imsd protocol client (ClientCheck.java) when the computer has a JDK.
# Needs python3. No container, no phone, no network.
#
#   sh devices/classic/android/ims-service/hosttest/run.sh [unittest arguments, e.g. -k Manifest]
set -eu
here=$(cd "$(dirname "$0")" && pwd)
exec python3 -B "$here/test_ims_service.py" "$@"
