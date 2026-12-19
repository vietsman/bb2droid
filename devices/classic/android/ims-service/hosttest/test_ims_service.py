#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
"""Host test of devices/classic/android/ims-service (Q20 IMS). Run by run.sh.

Static checks: the manifest is a service-only IMS app (BIND_IMS_SERVICE, the ImsService action, no
permission of its own, no activity); the module is a privileged platform-signed app with platform
APIs; the source logs nothing and ImsdClient uses no Android class (the host check compiles it).

Then, when the computer has a JDK, compiles ImsdClient with ClientCheck and runs it (the imsd
protocol against a scripted daemon). The Android classes need the framework jar and are compiled by
build.sh, in the build container. No container, no phone, no network.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ElementTree

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.dirname(HERE)
SRC = os.path.join(APP, 'src')
NS = '{http://schemas.android.com/apk/res/android}'
sys.dont_write_bytecode = True


def text(*path):
    with open(os.path.join(APP, *path), encoding='utf-8') as source:
        return source.read()


def java_sources():
    found = {}
    for top, _, names in os.walk(SRC):
        for name in names:
            if name.endswith('.java'):
                with open(os.path.join(top, name), encoding='utf-8') as source:
                    found[name] = source.read()
    return found


def code(source):
    """Java source without comments, so that a word in a comment does not count."""
    source = re.sub(r'/\*.*?\*/', '', source, flags=re.S)
    return re.sub(r'//[^\n]*', '', source)


class Manifest(unittest.TestCase):
    def test_manifest(self):
        manifest = ElementTree.fromstring(text('AndroidManifest.xml'))
        self.assertEqual(manifest.get('package'), 'org.bb2droid.ims')
        self.assertIsNone(manifest.get(NS + 'sharedUserId'))
        sdk = manifest.find('uses-sdk')
        self.assertEqual((sdk.get(NS + 'minSdkVersion'), sdk.get(NS + 'targetSdkVersion')), ('31', '32'))
        self.assertEqual(list(manifest.iter('uses-permission')), [])   # BIND_IMS_SERVICE is the framework's
        application = manifest.find('application')
        self.assertEqual(application.get(NS + 'label'), 'Q20 IMS')
        self.assertEqual(application.get(NS + 'allowBackup'), 'false')
        self.assertEqual([child.tag for child in application], ['service'])   # no activity
        service = application.find('service')
        self.assertEqual(service.get(NS + 'name'), '.Q20ImsService')
        self.assertEqual(service.get(NS + 'permission'), 'android.permission.BIND_IMS_SERVICE')
        self.assertEqual(service.get(NS + 'exported'), 'true')
        self.assertEqual([a.get(NS + 'name') for a in service.iter('action')],
                         ['android.telephony.ims.ImsService'])


class Module(unittest.TestCase):
    def test_module(self):
        bp = re.sub(r'//[^\n]*', '', text('Android.bp'))
        self.assertIn('android_app {', bp)
        self.assertIn('name: "Q20ImsService"', bp)
        self.assertIn('srcs: ["src/**/*.java"]', bp)
        self.assertIn('platform_apis: true', bp)          # ImsService and MmTelFeature are @SystemApi
        self.assertIn('certificate: "platform"', bp)
        self.assertIn('privileged: true', bp)


class Sources(unittest.TestCase):
    def test_sources(self):
        sources = java_sources()
        self.assertEqual(sorted(sources), ['ImsdClient.java', 'ImsdSocket.java', 'PcmBridge.java', 'Q20CallSession.java',
                                           'Q20ImsService.java', 'Q20MmTelFeature.java'])
        for name, source in sources.items():
            body = code(source)
            self.assertIsNone(re.search(r'\bLog\.', body), name)        # nothing is logged
            self.assertNotIn('System.out', body, name)
        # The protocol client is plain Java: the host check compiles it without Android.
        self.assertIsNone(re.search(r'\bandroid\.', code(sources['ImsdClient.java'])))
        # The service talks to imsd only through ImsdClient, and to the framework only through its stubs.
        for name in ('Q20ImsService.java', 'Q20MmTelFeature.java', 'Q20CallSession.java'):
            self.assertNotIn('LocalSocket', code(sources[name]), name)


class Client(unittest.TestCase):
    def test_client(self):
        """The imsd protocol against a scripted daemon, on the JDK (java 8 rules)."""
        javac, java = shutil.which('javac'), shutil.which('java')
        if not javac or not java:
            self.skipTest('no JDK')
        work = tempfile.mkdtemp(prefix='imscheck-')
        try:
            files = [os.path.join(SRC, 'org', 'bb2droid', 'ims', 'ImsdClient.java'),
                     os.path.join(HERE, 'ClientCheck.java')]
            subprocess.run([javac, '-encoding', 'UTF-8', '--release', '8', '-Xlint:all,-options',
                            '-Werror', '-d', work] + files, check=True)
            subprocess.run([java, '-ea', '-cp', work, 'org.bb2droid.ims.ClientCheck'], check=True)
        finally:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == '__main__':
    unittest.main()
