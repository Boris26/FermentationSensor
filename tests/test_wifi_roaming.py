"""Structural safety guards complement queued production-code behavior tests."""
from pathlib import Path
import unittest
ROOT=Path(__file__).parents[1]
NETWORK=(ROOT/'src/network/NetworkManager.cpp').read_text()
HEADER=(ROOT/'include/network/NetworkManager.h').read_text()
SCAN=(ROOT/'src/network/WifiScanSession.cpp').read_text()
POLICY=(ROOT/'include/network/WifiPolicy.h').read_text()
class WifiRoamingTests(unittest.TestCase):
 def test_initial_connection_scans_before_connecting(self):
  begin=NETWORK[NETWORK.index('void NetworkManager::begin'):NETWORK.index('void NetworkManager::quiesce')]
  self.assertIn('Action::Scan',begin);self.assertNotIn('WiFi.begin(',begin)
 def test_no_blocking_application_wait_or_additional_task(self):
  for code in (NETWORK,SCAN):
   for token in ('delay(', 'vTaskDelay(', 'xTaskCreate', 'waitForConnectResult(', 'scanNetworks('):self.assertNotIn(token,code)
  self.assertIn('sizeof(request), 0)',SCAN)
 def test_scan_parameters_are_fully_initialized(self):
  self.assertIn('wifi_scan_config_t config{};',SCAN)
  self.assertIn('config.home_chan_dwell_time = 30;',SCAN)
  self.assertIn('config.scan_time.passive = 360;',SCAN)
 def test_result_ownership_and_native_completion_fence(self):
  self.assertIn('postArduinoEvent(&marker)',SCAN)
  self.assertIn('resultsValid(static_cast<uint32_t>(millis()))',SCAN)
  self.assertIn('getScanInfoByIndex(static_cast<int>(index))',SCAN)
 def test_selected_ap_requires_verified_new_association(self):
  for token in ('_associationBaseline','_gotIpBaseline','same(ap.bssid,_target.bssid)','currentAp(ap)'):self.assertIn(token,NETWORK)
 def test_bounded_failure_cache_and_candidate_work(self):
  self.assertIn('_failed[8]',HEADER);self.assertIn('unsigned budget=8',NETWORK)
  self.assertIn('FailureTtlMs',NETWORK)
 def test_search_frequency_separate_from_switch_permission(self):
  self.assertIn('WifiPolicy::searchDue',NETWORK);self.assertIn('WifiPolicy::switchAllowed',NETWORK)
  for value in ('900000','60000','300000'):self.assertIn(value,POLICY)
 def test_storage_and_reconnect_ownership(self):
  self.assertLess(NETWORK.index('WiFi.persistent(false)'),NETWORK.index('WiFi.mode(WIFI_STA)'))
  self.assertIn('esp_wifi_set_storage(WIFI_STORAGE_RAM)',NETWORK)
  self.assertIn('WiFi.setAutoReconnect(false)',NETWORK)
  self.assertIn('_scan.beginBarrier(now)',NETWORK)
if __name__=='__main__':unittest.main()
