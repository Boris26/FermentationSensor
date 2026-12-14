"""Compile the shared policy with ESP32-width clocks and exercise boundaries."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class WifiPolicyTests(unittest.TestCase):
    def test_search_and_switch_decisions(self):
        source = r'''
#include "network/WifiPolicy.h"
#include <cassert>
#include <cstdint>
using namespace WifiPolicy;
int main() {
    assert(!searchDue(899999,0,-65,false));
    assert(searchDue(900000,0,-65,false));
    assert(!searchDue(59999,0,-70,false));
    assert(searchDue(60000,0,-70,false));
    assert(!searchDue(60000,0,-69,false));
    assert(searchDue(60000,0,-35,true));
    assert(!searchDue(59999,0,-35,true));
    // Healthy current link can be improved, but only by >=10dB.
    assert(switchAllowed(0,0,false,-65,-55));
    assert(!switchAllowed(0,0,false,-65,-56));
    assert(!switchAllowed(0,0,false,-65,-65));
    assert(!switchAllowed(0,0,false,-65,-75));
    assert(!switchAllowed(299999,0,true,-75,-35));
    assert(switchAllowed(300000,0,true,-75,-35));
    // Observations continue during cooldown, including post-fallback.
    assert(searchDue(60000,0,-75,false));
    assert(searchDue(60000,0,-65,true));
    assert(!switchAllowed(60000,0,true,-75,-35));
    const uint32_t nearWrap = UINT32_MAX-1000;
    assert(!searchDue(uint32_t(nearWrap+59999),nearWrap,-70,false));
    assert(searchDue(uint32_t(nearWrap+60000),nearWrap,-70,false));
    assert(!switchAllowed(uint32_t(nearWrap+299999),nearWrap,true,-65,-35));
    assert(switchAllowed(uint32_t(nearWrap+300000),nearWrap,true,-65,-35));
    assert(searchDue(uint32_t(nearWrap+900000),nearWrap,-65,false));
}
'''
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary)
            (path / 'policy.cpp').write_text(source)
            subprocess.run(['g++', '-std=c++14', '-Wall', '-Wextra', '-Werror',
                            '-I', str(ROOT / 'include'), str(path / 'policy.cpp'),
                            '-o', str(path / 'policy')], check=True)
            subprocess.run([str(path / 'policy')], check=True, timeout=5)


if __name__ == '__main__':
    unittest.main()
