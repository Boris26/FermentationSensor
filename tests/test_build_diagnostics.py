"""Build identity and privacy regression checks without firmware or network access."""
from pathlib import Path
import runpy
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]

class BuildDiagnosticsTests(unittest.TestCase):
    def test_bssid_diagnostics_survive_but_credentials_do_not(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / 'privacy.cpp'
            source.write_text(r'''
#include "network/SerialLogPrivacy.h"
#include <cassert>
int main() {
  for (auto line : {"WIFI_CONNECTED bssid=aa:bb:cc:dd:ee:ff", "target_bssid=11 actual_bssid=22", "WIFI_SCAN generation=2 error=-1"})
    assert(!SerialLogPrivacy::sensitive(line));
  for (auto line : {"ssid=private bssid=aa", "Stored SSID: private", "Password: secret", "passphrase=value", "credentials stored", "TOKEN=x", "Bearer x", "psk=value", "target_ssid=private", "wifiSSID=private"})
    assert(SerialLogPrivacy::sensitive(line));
}
'''.replace('#include <cassert>', '#include <cassert>\n#include <initializer_list>'))
            binary = Path(directory) / 'privacy'
            subprocess.run(['g++', '-std=c++11', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT/'include'), str(source), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_build_identity_captures_full_commit_and_untracked_dirty(self):
        with tempfile.TemporaryDirectory() as directory:
            framework = Path(directory)
            for path, content in {
                'package.json': '{"version":"4.20017.test+sha.abc"}',
                'cores/esp32/esp_arduino_version.h': '#define ESP_ARDUINO_VERSION_MAJOR 2\n#define ESP_ARDUINO_VERSION_MINOR 0\n#define ESP_ARDUINO_VERSION_PATCH 17\n',
                'tools/sdk/esp32s3/include/esp_common/include/esp_idf_version.h': '#define ESP_IDF_VERSION_MAJOR 4\n#define ESP_IDF_VERSION_MINOR 4\n#define ESP_IDF_VERSION_PATCH 7\n',
            }.items():
                target = framework/path
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(content)
            class Environment:
                definitions = []
                def subst(self, value): return str(ROOT)
                def Append(self, CPPDEFINES): self.definitions.extend(CPPDEFINES)
                def StringifyMacro(self, value): return value
                def PioPlatform(self): return self
                def get_package_dir(self, name): return str(framework)
            def git(args, **kwargs):
                if args[1:3] == ['tag', '--list']: return ''
                if args[1:3] == ['rev-parse', 'HEAD']: return 'a'*40
                if args[1:3] == ['status', '--porcelain']:
                    self.assertIn('--untracked-files=normal', args)
                    return '?? local.cpp'
                raise AssertionError(args)
            env = Environment()
            with patch('subprocess.check_output', side_effect=git):
                runpy.run_path(str(ROOT/'scripts/firmware_version.py'), init_globals={'Import':lambda _:None, 'env':env})
            definitions = dict(env.definitions)
            self.assertEqual(definitions['BUILD_GIT_COMMIT'], 'a'*40)
            self.assertEqual(definitions['BUILD_GIT_DIRTY'], 'true')
            self.assertEqual(definitions['BUILD_ARDUINO_VERSION'], '2.0.17')
            self.assertEqual(definitions['BUILD_IDF_VERSION'], '4.4.7')
            self.assertEqual(definitions['BUILD_FRAMEWORK_PACKAGE'], '4.20017.test+sha.abc')

if __name__ == '__main__': unittest.main()
