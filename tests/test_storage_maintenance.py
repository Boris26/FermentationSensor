import unittest
import subprocess
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "src/storage/StorageMaintenance.cpp").read_text()
MAIN = (ROOT / "src/app/FermentationSensorApplication.cpp").read_text()
CONSOLE = (ROOT / "src/app/StorageMaintenanceConsole.cpp").read_text()
TRANSPORT = (ROOT / "src/app/MeasurementTransport.cpp").read_text()


class StorageMaintenanceArchitectureTests(unittest.TestCase):
    def test_all_application_records_are_backed_up_restored_and_verified(self):
        for key in ("DEVICE_KEY", "WIFI_KEY", "TEMPERATURE_KEY", "GATEWAY_KEY", "SEQUENCE_KEY"):
            self.assertIn(f"backupRecord(_storage, {key}", SOURCE)
            self.assertIn(f"restoreRecord(_storage, {key}", SOURCE)
            self.assertIn(f"verifyRecord(_storage, {key}", SOURCE)

    def test_identity_and_sequence_are_mandatory(self):
        self.assertIn("backupRecord(_storage, DEVICE_KEY, true", SOURCE)
        self.assertIn("backupRecord(_storage, SEQUENCE_KEY, true", SOURCE)

    def test_reset_happens_only_after_complete_valid_backup(self):
        backup = SOURCE.index("STORAGE_MAINTENANCE_BACKUP_OK")
        reset = SOURCE.index("resetForMaintenance()")
        self.assertLess(backup, reset)
        self.assertIn('return fail("BACKUP")', SOURCE[:backup])

    def test_restore_and_verify_fail_closed(self):
        self.assertIn('return fail("RESTORE")', SOURCE)
        self.assertIn('return fail("VERIFY")', SOURCE)
        self.assertLess(SOURCE.index("STORAGE_MAINTENANCE_RESTORE_OK"),
                        SOURCE.index("STORAGE_MAINTENANCE_SUCCESS"))

    def test_sequence_record_is_validated_without_reinitialization(self):
        self.assertIn("MEASUREMENT_SEQUENCE_INITIAL_START", SOURCE)
        self.assertIn("nextBlockStart % MEASUREMENT_SEQUENCE_BLOCK_SIZE", SOURCE)
        self.assertNotRegex(SOURCE, r"nextBlockStart\s*=\s*MEASUREMENT_SEQUENCE_INITIAL_START")

    def test_internal_tdbs_record_is_not_copied(self):
        self.assertNotIn('"TDBS"', SOURCE)

    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        directory = Path(cls.directory.name)
        (directory / "Arduino.h").write_text(r"""
#pragma once
#include <string>
struct SerialStub {
    std::string input, output;
    unsigned flushes = 0;
    int available() { return input.size(); }
    int read() { char c = input[0]; input.erase(0,1); return c; }
    void println(const char* line) { output += line; output += '\n'; }
    void flush() { ++flushes; }
};
extern SerialStub Serial;
struct EspStub { unsigned restarts = 0; void restart() { ++restarts; } };
extern EspStub ESP;
extern unsigned long waitedMs;
inline void delay(unsigned long ms) { waitedMs += ms; }
""")
        (directory / "storage").mkdir()
        (directory / "network").mkdir()
        (directory / "network/SerialLogger.h").write_text("#pragma once\n")
        (directory / "storage/StorageMaintenance.h").write_text(r"""
#pragma once
class StorageMaintenance {
public:
    bool result = true;
    unsigned calls = 0;
    bool compactPersistentStorage() { ++calls; return result; }
};
""")
        harness = directory / "console.cpp"
        harness.write_text(r"""
#include "Arduino.h"
#include "storage/StorageMaintenance.h"
#include "app/StorageMaintenanceConsole.h"
#include <cassert>
SerialStub Serial;
EspStub ESP;
unsigned long waitedMs = 0;
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string scenario = argv[1];
    StorageMaintenance maintenance;
    StorageMaintenanceConsole console(maintenance);
    if (scenario == "ready") {
        Serial.input = "COMPACT_STORAGE\n";
        console.update(true);
        assert(maintenance.calls == 0 && !Serial.input.empty());
        console.update(false);
        assert(maintenance.calls == 1 && ESP.restarts == 1);
    } else if (scenario == "wrong") {
        Serial.input = "WRONG\nCOMPACT_STORAGE_extra\nCOMPACT_STORAGE\r\n";
        console.update(false);
        assert(maintenance.calls == 1 && ESP.restarts == 1 && Serial.input.empty());
    } else if (scenario == "once") {
        Serial.input = "COMPACT_STORAGE\nCOMPACT_STORAGE\n";
        console.update(false);
        assert(maintenance.calls == 1 && !Serial.input.empty());
    } else if (scenario == "restart") {
        Serial.input = "COMPACT_STORAGE\n";
        console.update(false);
        assert(maintenance.calls == 1 && ESP.restarts == 1);
        assert(Serial.flushes == 1 && waitedMs == 50);
        assert(Serial.output.find("STORAGE_MAINTENANCE_RESTARTING") != std::string::npos);
    } else assert(false);
}
""")
        cls.executable = directory / "console"
        subprocess.run([
            "g++", "-std=c++11", "-Wall", "-Wextra", "-Werror", "-I", str(directory),
            "-I", str(ROOT / "include"), str(harness),
            str(ROOT / "src/app/StorageMaintenanceConsole.cpp"), "-o", str(cls.executable),
        ], check=True)

    def run_console(self, scenario):
        subprocess.run([str(self.executable), scenario], check=True, timeout=5)

    def test_runtime_reset_does_not_call_flash(self):
        body = MAIN.split("void FermentationSensorApplication::resetRuntimeMeasurementState()", 1)[1].split("}", 1)[0]
        self.assertNotIn("flashStorage", body)
        self.assertIn("_measurementTransport.resetRuntimeState()", body)
        reset = TRANSPORT.split("void MeasurementTransport::resetRuntimeState()", 1)[1].split(
            "void MeasurementTransport::update", 1
        )[0]
        self.assertIn("_outbox.resetRuntimeState();", reset)
        self.assertNotIn("_sequenceSource", reset)

    def test_factory_reset_and_compaction_are_separate(self):
        factory = MAIN.split("bool FermentationSensorApplication::factoryReset()", 1)[1].split("}", 1)[0]
        maintenance = SOURCE.split("bool StorageMaintenance::compactPersistentStorage()", 1)[1]
        self.assertIn("_flashStorage.factoryReset()", factory)
        self.assertNotIn("factoryReset", maintenance)

    def test_storage_command_is_only_processed_while_sequence_storage_failed(self):
        self.run_console("ready")

    def test_wrong_complete_command_is_ignored(self):
        self.run_console("wrong")

    def test_compact_command_runs_maintenance_exactly_once(self):
        self.run_console("once")

    def test_maintenance_is_announced_only_after_sequence_failure(self):
        setup = MAIN.split("void FermentationSensorApplication::begin()", 1)[1].split(
            "void FermentationSensorApplication::update()", 1
        )[0]
        before, failure = setup.split("if (!_measurementSequenceReady)", 1)
        self.assertIn("_maintenanceConsole.announceAvailable();", failure.split("}", 1)[0])
        self.assertNotIn("_maintenanceConsole.announceAvailable();", before)

    def test_command_remains_available_in_normal_loop(self):
        loop = MAIN.split("void FermentationSensorApplication::update()", 1)[1]
        self.assertIn("_maintenanceConsole.update(_measurementSequenceReady);", loop)
        self.assertLess(loop.index("_maintenanceConsole.update("),
                        loop.index("_sensorSession.updateInput();"))

    def test_success_restarts_instead_of_reusing_allocator(self):
        self.run_console("restart")
        self.assertNotIn("measurementSequenceAllocator", CONSOLE)

    def test_required_diagnostics_are_present_without_secret_values(self):
        for event in ("START", "BACKUP_OK", "RESET_OK", "RESTORE_OK", "SUCCESS"):
            self.assertIn(f"STORAGE_MAINTENANCE_{event}", SOURCE)
        self.assertIn("STORAGE_MAINTENANCE_FAILED,", SOURCE)
        self.assertNotIn("Serial.println(device", SOURCE)
        self.assertNotIn("Serial.println(wifi", SOURCE)


if __name__ == "__main__":
    unittest.main()
