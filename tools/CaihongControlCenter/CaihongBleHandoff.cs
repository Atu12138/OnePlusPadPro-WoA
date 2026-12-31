using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text.RegularExpressions;
using System.Threading;
using Windows.Devices.Bluetooth;
using Windows.Devices.Bluetooth.Advertisement;
using Windows.Devices.Bluetooth.GenericAttributeProfile;
using Windows.Devices.Enumeration;
using Windows.Foundation;

namespace CaihongBleHandoff
{
    internal static class Program
    {
        private static readonly Guid HidServiceUuid = new Guid("00001812-0000-1000-8000-00805f9b34fb");

        private static T AwaitOp<T>(IAsyncOperation<T> op, int timeoutMs)
        {
            if (op == null) return default(T);
            int waited = 0;
            while (op.Status == AsyncStatus.Started && waited < timeoutMs)
            {
                Thread.Sleep(25);
                waited += 25;
            }
            if (op.Status == AsyncStatus.Completed)
            {
                return op.GetResults();
            }
            if (op.Status == AsyncStatus.Error)
            {
                Console.WriteLine("BLE_OP_ERR=" + (op.ErrorCode != null ? op.ErrorCode.Message : "unknown"));
            }
            else if (op.Status == AsyncStatus.Started)
            {
                Console.WriteLine("BLE_OP_TIMEOUT=" + timeoutMs);
                try { op.Cancel(); } catch { }
            }
            return default(T);
        }

        private static string CleanHex(string mac)
        {
            if (string.IsNullOrEmpty(mac)) return "";
            string h = Regex.Replace(mac.Trim(), "[^0-9A-Fa-f]", "").ToUpperInvariant();
            return h.Length == 12 ? h : "";
        }

        private static string ReverseHex(string h)
        {
            if (string.IsNullOrEmpty(h) || h.Length != 12) return "";
            return h.Substring(10, 2) + h.Substring(8, 2) + h.Substring(6, 2) +
                   h.Substring(4, 2) + h.Substring(2, 2) + h.Substring(0, 2);
        }

        private static string FormatMac(ulong addr)
        {
            string h = addr.ToString("X12", CultureInfo.InvariantCulture);
            return h.Substring(0, 2) + ":" + h.Substring(2, 2) + ":" + h.Substring(4, 2) + ":" +
                   h.Substring(6, 2) + ":" + h.Substring(8, 2) + ":" + h.Substring(10, 2);
        }

        private static int ScoreDevice(ulong addr, string name, bool hasHidUuid, short rssi, string macHex, string revHex, string extraKw)
        {
            string hex = addr.ToString("X12", CultureInfo.InvariantCulture);
            int score = 0;
            if (macHex.Length == 12 && hex == macHex) score = 120;
            if (revHex.Length == 12 && hex == revHex && score < 120) score = 120;
            if (!string.IsNullOrEmpty(name))
            {
                string low = name.ToLowerInvariant();
                if (low.IndexOf("oneplus") >= 0 && (low.IndexOf("key") >= 0 || low.IndexOf("pad") >= 0)) { if (score < 110) score = 110; }
                if (low.IndexOf("oppo") >= 0 && (low.IndexOf("key") >= 0 || low.IndexOf("pad") >= 0)) { if (score < 110) score = 110; }
                if (low.IndexOf("keyboard") >= 0) { if (score < 95) score = 95; }
                if (low.IndexOf("tinno") >= 0) { if (score < 95) score = 95; }
                if (low.IndexOf("smart") >= 0 && hasHidUuid) { if (score < 90) score = 90; }
                if (low.IndexOf("oneplus") >= 0 || low.IndexOf("oppo") >= 0) { if (score < 65) score = 65; }
                if (!string.IsNullOrEmpty(extraKw) && low.IndexOf(extraKw.ToLowerInvariant()) >= 0) { if (score < 85) score = 85; }
            }
            if (hasHidUuid && rssi >= -70 && score < 75) score = 75;
            return score;
        }

        private static bool TryConnect(ulong addr, string fallbackName)
        {
            Console.WriteLine("BLE_CONNECT_TRY addr=" + FormatMac(addr) + " name=" + (fallbackName ?? ""));
            BluetoothLEDevice dev = null;
            try
            {
                dev = AwaitOp(BluetoothLEDevice.FromBluetoothAddressAsync(addr), 3000);
                if (dev == null)
                {
                    Console.WriteLine("BLE_CONNECT_NOT_FOUND addr=" + FormatMac(addr));
                    return false;
                }
                string name = string.IsNullOrEmpty(dev.Name) ? (fallbackName ?? "") : dev.Name;
                bool isPaired = false;
                bool canPair = false;
                if (dev.DeviceInformation != null && dev.DeviceInformation.Pairing != null)
                {
                    isPaired = dev.DeviceInformation.Pairing.IsPaired;
                    canPair = dev.DeviceInformation.Pairing.CanPair;
                }
                Console.WriteLine("BLE_DEVICE name=" + name + " paired=" + isPaired + " canPair=" + canPair + " conn=" + dev.ConnectionStatus);

                if (!isPaired && canPair && dev.DeviceInformation != null && dev.DeviceInformation.Pairing != null)
                {
                    try
                    {
                        DeviceInformationCustomPairing custom = dev.DeviceInformation.Pairing.Custom;
                        TypedEventHandler<DeviceInformationCustomPairing, DevicePairingRequestedEventArgs> handler =
                            delegate(DeviceInformationCustomPairing sender, DevicePairingRequestedEventArgs args)
                            {
                                Console.WriteLine("BLE_PAIR_REQ kind=" + args.PairingKind);
                                if (args.PairingKind == DevicePairingKinds.ConfirmOnly ||
                                    args.PairingKind == DevicePairingKinds.ConfirmPinMatch ||
                                    args.PairingKind == DevicePairingKinds.DisplayPin)
                                {
                                    args.Accept();
                                }
                            };
                        custom.PairingRequested += handler;
                        DevicePairingResult pr = AwaitOp(custom.PairAsync(
                            DevicePairingKinds.ConfirmOnly | DevicePairingKinds.ConfirmPinMatch,
                            DevicePairingProtectionLevel.None), 6000);
                        Console.WriteLine("BLE_PAIR_RESULT=" + (pr != null ? pr.Status.ToString() : "null"));
                        if (pr == null || (pr.Status != DevicePairingResultStatus.Paired &&
                            pr.Status != DevicePairingResultStatus.AlreadyPaired))
                        {
                            DevicePairingResult pr2 = AwaitOp(dev.DeviceInformation.Pairing.PairAsync(DevicePairingProtectionLevel.None), 5000);
                            Console.WriteLine("BLE_PAIR_FALLBACK=" + (pr2 != null ? pr2.Status.ToString() : "null"));
                        }
                        Thread.Sleep(500);
                    }
                    catch (Exception pex)
                    {
                        Console.WriteLine("BLE_PAIR_ERR=" + pex.Message);
                    }
                }

                GattDeviceServicesResult gatt = AwaitOp(dev.GetGattServicesForUuidAsync(HidServiceUuid, BluetoothCacheMode.Uncached), 4000);
                int cnt = (gatt != null && gatt.Services != null) ? gatt.Services.Count : 0;
                Console.WriteLine("BLE_GATT=" + (gatt != null ? gatt.Status.ToString() : "null") + " services=" + cnt + " conn=" + dev.ConnectionStatus);
                bool ok = (gatt != null && gatt.Status == GattCommunicationStatus.Success && cnt > 0) ||
                          (dev.ConnectionStatus == BluetoothConnectionStatus.Connected);
                if (ok)
                {
                    Console.WriteLine("BLE_DEVICE_NAME=" + name);
                    Console.WriteLine("BLE_CONNECTED=1");
                    return true;
                }
                return false;
            }
            catch (Exception ex)
            {
                Console.WriteLine("BLE_CONNECT_ERR=" + ex.Message);
                return false;
            }
            finally
            {
                if (dev != null)
                {
                    try { dev.Dispose(); } catch { }
                }
            }
        }

        public static int Main(string[] args)
        {
            Console.WriteLine("BLE_BEGIN=1");
            try
            {
                string macArg = args.Length > 0 ? args[0] : "";
                string extraKw = args.Length > 1 ? args[1] : "";
                int scanMs = 5000;
                if (args.Length > 2)
                {
                    int parsed;
                    if (int.TryParse(args[2], out parsed) && parsed >= 1000 && parsed <= 15000) scanMs = parsed;
                }

                string macHex = CleanHex(macArg);
                string revHex = ReverseHex(macHex);

                // 1. Check already-paired BLE devices first
                try
                {
                    string sel = BluetoothLEDevice.GetDeviceSelectorFromPairingState(true);
                    DeviceInformationCollection paired = AwaitOp(DeviceInformation.FindAllAsync(sel), 3000);
                    if (paired != null)
                    {
                        foreach (DeviceInformation di in paired)
                        {
                            string idHex = CleanHex(di.Id.Length >= 17 ? di.Id.Substring(di.Id.Length - 17) : di.Id);
                            ulong a = 0UL;
                            if (idHex.Length == 12) ulong.TryParse(idHex, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out a);
                            int sc = ScoreDevice(a, di.Name, true, -40, macHex, revHex, extraKw);
                            Console.WriteLine("BLE_PAIRED name=" + di.Name + " id=" + di.Id + " score=" + sc);
                            if (sc >= 85 && a != 0UL)
                            {
                                if (TryConnect(a, di.Name))
                                {
                                    Console.WriteLine("BLE_DONE=1");
                                    return 0;
                                }
                            }
                        }
                    }
                }
                catch (Exception ex)
                {
                    Console.WriteLine("BLE_PAIRED_ERR=" + ex.Message);
                }

                // 2. Active BLE Advertisement scan!
                object sync = new object();
                Dictionary<ulong, string> seenNames = new Dictionary<ulong, string>();
                Dictionary<ulong, bool> seenHid = new Dictionary<ulong, bool>();
                Dictionary<ulong, short> seenRssi = new Dictionary<ulong, short>();
                ulong bestAddr = 0UL;
                string bestName = "";
                int bestScore = 0;
                ManualResetEventSlim hitEvent = new ManualResetEventSlim(false);

                BluetoothLEAdvertisementWatcher watcher = new BluetoothLEAdvertisementWatcher();
                watcher.ScanningMode = BluetoothLEScanningMode.Active;
                TypedEventHandler<BluetoothLEAdvertisementWatcher, BluetoothLEAdvertisementReceivedEventArgs> rxHandler =
                    delegate(BluetoothLEAdvertisementWatcher sender, BluetoothLEAdvertisementReceivedEventArgs ev)
                    {
                        try
                        {
                            ulong a = ev.BluetoothAddress;
                            string nm = (ev.Advertisement != null && !string.IsNullOrEmpty(ev.Advertisement.LocalName)) ? ev.Advertisement.LocalName : "";
                            bool hasHid = false;
                            if (ev.Advertisement != null && ev.Advertisement.ServiceUuids != null)
                            {
                                foreach (Guid u in ev.Advertisement.ServiceUuids)
                                {
                                    if (u == HidServiceUuid) { hasHid = true; break; }
                                }
                            }
                            lock (sync)
                            {
                                string prevName;
                                if (seenNames.TryGetValue(a, out prevName) && string.IsNullOrEmpty(nm)) nm = prevName;
                                seenNames[a] = nm;
                                bool prevHid;
                                if (seenHid.TryGetValue(a, out prevHid) && prevHid) hasHid = true;
                                seenHid[a] = hasHid;
                                seenRssi[a] = ev.RawSignalStrengthInDBm;

                                int sc = ScoreDevice(a, nm, hasHid, ev.RawSignalStrengthInDBm, macHex, revHex, extraKw);
                                if (sc > bestScore)
                                {
                                    bestScore = sc;
                                    bestAddr = a;
                                    bestName = nm;
                                    if (bestScore >= 95) hitEvent.Set();
                                }
                            }
                        }
                        catch { }
                    };
                watcher.Received += rxHandler;

                Console.WriteLine("BLE_SCAN_START ms=" + scanMs + " target=" + macHex + " rev=" + revHex);
                try
                {
                    watcher.Start();
                    hitEvent.Wait(scanMs);
                    watcher.Stop();
                }
                catch (Exception ex)
                {
                    Console.WriteLine("BLE_SCAN_ERR=" + ex.Message);
                }

                lock (sync)
                {
                    Console.WriteLine("BLE_SCAN_COUNT=" + seenNames.Count);
                    foreach (KeyValuePair<ulong, string> kv in seenNames)
                    {
                        bool h = seenHid.ContainsKey(kv.Key) && seenHid[kv.Key];
                        short r = seenRssi.ContainsKey(kv.Key) ? seenRssi[kv.Key] : (short)-127;
                        if (!string.IsNullOrEmpty(kv.Value) || h || r >= -72)
                        {
                            Console.WriteLine("BLE_SEEN addr=" + FormatMac(kv.Key) + " rssi=" + r + " hid=" + (h ? 1 : 0) + " name=" + kv.Value);
                        }
                    }
                }

                if (bestAddr != 0UL && bestScore >= 65)
                {
                    Console.WriteLine("BLE_ADV_MATCH addr=" + FormatMac(bestAddr) + " score=" + bestScore + " name=" + bestName);
                    if (TryConnect(bestAddr, bestName))
                    {
                        Console.WriteLine("BLE_DONE=1");
                        return 0;
                    }
                }

                // 3. Direct known-MAC attempts (normal & reversed) as final fallback
                List<string> cands = new List<string>();
                if (macHex.Length == 12) cands.Add(macHex);
                if (revHex.Length == 12 && revHex != macHex) cands.Add(revHex);
                foreach (string c in cands)
                {
                    ulong a;
                    if (ulong.TryParse(c, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out a))
                    {
                        if (TryConnect(a, ""))
                        {
                            Console.WriteLine("BLE_DONE=1");
                            return 0;
                        }
                    }
                }

                Console.WriteLine("BLE_CONNECTED=0");
                Console.WriteLine("BLE_DONE=1");
                return 1;
            }
            catch (Exception ex)
            {
                Console.WriteLine("BLE_FATAL=" + ex.Message);
                return 3;
            }
        }
    }
}
