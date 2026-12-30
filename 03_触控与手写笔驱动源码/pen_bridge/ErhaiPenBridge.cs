// SPDX-License-Identifier: BSD-2-Clause-Patent
// 一加平板 2 Pro (Erhai) 原装手写笔原生 WinRT BLE GATT 自动激活守护进程
// 1:1 移植自 yzddmr6/onepluspad-2pro-macos v0.16.0 (userland/stylus/PenSession.h + ErhaiPen.m)
// 能力：
//   1) BluetoothLEAdvertisementWatcher 实时监听未配对/已配对笔广播，取下即自动连接，无需手工配对
//   2) GATT 专有服务 18092DBC + 命令特征 18093046 订阅 ValueChanged Notify，完整消费 kPenAskFirmware 9B 应答
//   3) 兼容 180A/2A26 标准固件读取，按 6 种固件前缀自动写入 erhai_touch\Parameters\PenType (1..6)
//   4) 联动 sia9177\PenChargerStatus\Attached 磁吸充电态，吸附自动切 PenType=0 + kPenDocked，取下自动恢复

using System;
using System.Collections.Concurrent;
using System.IO;
using System.Runtime.InteropServices.WindowsRuntime;
using System.Text;
using System.Threading;
using Microsoft.Win32;
using Windows.Devices.Bluetooth;
using Windows.Devices.Bluetooth.Advertisement;
using Windows.Devices.Bluetooth.GenericAttributeProfile;
using Windows.Devices.Enumeration;
using Windows.Foundation;
using Windows.Storage.Streams;

namespace ErhaiPenBridgeApp {

    public static class PenProtocol {
        public static readonly Guid PenServiceUuid  = new Guid("18092DBC-2A69-11EC-8D3D-0242AC130003");
        public static readonly Guid PenCommandUuid  = new Guid("18093046-2A69-11EC-8D3D-0242AC130003");
        public static readonly Guid DeviceInfoUuid  = new Guid("0000180A-0000-1000-8000-00805F9B34FB");
        public static readonly Guid FirmwareRevUuid = new Guid("00002A26-0000-1000-8000-00805F9B34FB");

        public static readonly byte[] FrameStart       = new byte[] { 0x2C, 0x90, 0x01, 0x01, 0x01 };
        public static readonly byte[] FrameLifted      = new byte[] { 0x2C, 0x39, 0x01, 0x01 };
        public static readonly byte[] FrameDocked      = new byte[] { 0x2C, 0x38, 0x01, 0x01 };
        public static readonly byte[] FrameAskFirmware = new byte[] { 0x2C, 0x06, 0x01, 0x05 };

        private static readonly string[] KnownPrefixes = new string[] {
            "OnePlus Pencil",
            "OnePlus Stylo",
            "OnePlus Pad Go 2 Stylo",
            "OPPO Pencil",
            "realme Pencil"
        };

        public static bool IsCandidateName(string name) {
            if (string.IsNullOrEmpty(name)) return false;
            for (int i = 0; i < KnownPrefixes.Length; i++) {
                if (name.StartsWith(KnownPrefixes[i], StringComparison.OrdinalIgnoreCase)) return true;
            }
            return false;
        }

        public static int PenTypeForFirmware(string v) {
            if (string.IsNullOrEmpty(v) || v.Length < 5 || v[4] != '.') return 0;
            for (int i = 0; i < 4; i++) {
                char c = v[i];
                bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
                if (!hex) return 0;
            }
            if (v.StartsWith("4857", StringComparison.OrdinalIgnoreCase)) return 1;
            if (v.StartsWith("4D45.03", StringComparison.OrdinalIgnoreCase)) return 3;
            if (v.StartsWith("5357.01", StringComparison.OrdinalIgnoreCase)) return 4;
            if (v.StartsWith("4D45.04", StringComparison.OrdinalIgnoreCase)) return 5;
            if (v.StartsWith("4D45.05", StringComparison.OrdinalIgnoreCase)) return 6;
            if (v.StartsWith("4D45", StringComparison.OrdinalIgnoreCase)) return 2;
            return 1;
        }

        // 对齐上游 PenSession.h penReceived：解析 9 字节固件应答帧 2C 06 01 05 XX XX XX XX XX
        public static string ParseFirmwareNotify(byte[] bytes) {
            if (bytes == null || bytes.Length < 9) return null;
            for (int i = 0; i < 4; i++) {
                if (bytes[i] != FrameAskFirmware[i]) return null;
            }
            return string.Format("{0:X2}{1:X2}.{2:X2}.{3:X2}.{4:X2}",
                bytes[4], bytes[5], bytes[6], bytes[7], bytes[8]);
        }

        public static int EffectiveScanType(bool docked, int manualOverride, int penType) {
            if (docked) return 0;
            if (manualOverride >= 0 && manualOverride <= 6) return manualOverride;
            return (penType >= 1 && penType <= 6) ? penType : 1;
        }
    }

    internal sealed class BridgeState {
        public ulong  RememberedAddr = 0;
        public string RememberedId = "";
        public string RememberedName = "";
        public int    PenType = 1;
        public string Firmware = "";
        public int    ManualOverride = -1;
        public string Stage = "idle";
        public bool   Docked = false;
        public bool   Linked = false;
        public bool   AdvWatcherRunning = false;
        public int    Acknowledged = 0;
        public int    NotifyCount = 0;
        public string LastError = "";
    }

    internal static class Program {
        private static readonly string BaseDir = AppDomain.CurrentDomain.BaseDirectory;
        private static readonly string LogPath = Path.Combine(BaseDir, "pen-bridge-status.log");
        private static readonly string StatePath = Path.Combine(BaseDir, "pen-state.json");
        private const string TouchParamSubKey = @"SYSTEM\CurrentControlSet\Services\erhai_touch\Parameters";
        private const string ChargerStatusSubKey = @"SYSTEM\CurrentControlSet\Services\sia9177\PenChargerStatus";

        private static readonly object StateLock = new object();
        private static readonly BridgeState State = new BridgeState();
        private static readonly ConcurrentQueue<Tuple<ulong, string>> AdvCandidates = new ConcurrentQueue<Tuple<ulong, string>>();
        private static readonly ConcurrentDictionary<ulong, DateTime> AdvCooldown = new ConcurrentDictionary<ulong, DateTime>();

        private static BluetoothLEAdvertisementWatcher _watcher;
        private static BluetoothLEDevice _bleDev;
        private static GattDeviceService _penSvc;
        private static GattDeviceService _infoSvc;
        private static GattCharacteristic _cmdChar;

        private static string EscapeJson(string s) {
            if (string.IsNullOrEmpty(s)) return "";
            return s.Replace("\\", "\\\\").Replace("\"", "\\\"").Replace("\r", "").Replace("\n", " ");
        }

        private static void Note(string msg) {
            try {
                FileInfo fi = new FileInfo(LogPath);
                if (fi.Exists && fi.Length > 524288) {
                    string prev = LogPath + ".previous";
                    if (File.Exists(prev)) File.Delete(prev);
                    File.Move(LogPath, prev);
                }
                File.AppendAllText(LogPath, DateTime.Now.ToString("HH:mm:ss") + " " + msg + Environment.NewLine, Encoding.UTF8);
            } catch {}
        }

        private static void SaveState() {
            try {
                string json;
                lock (StateLock) {
                    json = "{\r\n" +
                        "  \"RememberedAddr\": \"" + (State.RememberedAddr != 0 ? State.RememberedAddr.ToString("X12") : "") + "\",\r\n" +
                        "  \"RememberedId\": \"" + EscapeJson(State.RememberedId) + "\",\r\n" +
                        "  \"RememberedName\": \"" + EscapeJson(State.RememberedName) + "\",\r\n" +
                        "  \"PenType\": " + State.PenType + ",\r\n" +
                        "  \"Firmware\": \"" + EscapeJson(State.Firmware) + "\",\r\n" +
                        "  \"ManualOverride\": " + State.ManualOverride + ",\r\n" +
                        "  \"Stage\": \"" + EscapeJson(State.Stage) + "\",\r\n" +
                        "  \"Docked\": " + (State.Docked ? "true" : "false") + ",\r\n" +
                        "  \"Linked\": " + (State.Linked ? "true" : "false") + ",\r\n" +
                        "  \"AdvWatcherRunning\": " + (State.AdvWatcherRunning ? "true" : "false") + ",\r\n" +
                        "  \"Acknowledged\": " + State.Acknowledged + ",\r\n" +
                        "  \"NotifyCount\": " + State.NotifyCount + ",\r\n" +
                        "  \"LastError\": \"" + EscapeJson(State.LastError) + "\",\r\n" +
                        "  \"UpdatedAt\": \"" + DateTime.Now.ToString("s") + "\"\r\n" +
                        "}\r\n";
                }
                File.WriteAllText(StatePath, json, Encoding.UTF8);
            } catch {}
        }

        private static string ReadJsonString(string text, string key) {
            string pat = "\"" + key + "\"";
            int p = text.IndexOf(pat, StringComparison.Ordinal);
            if (p < 0) return null;
            int c = text.IndexOf(':', p + pat.Length);
            if (c < 0) return null;
            int q1 = text.IndexOf('"', c + 1);
            if (q1 < 0) return null;
            int q2 = text.IndexOf('"', q1 + 1);
            if (q2 < 0) return null;
            return text.Substring(q1 + 1, q2 - q1 - 1).Replace("\\\\", "\\");
        }

        private static int? ReadJsonInt(string text, string key) {
            string pat = "\"" + key + "\"";
            int p = text.IndexOf(pat, StringComparison.Ordinal);
            if (p < 0) return null;
            int c = text.IndexOf(':', p + pat.Length);
            if (c < 0) return null;
            int s = c + 1;
            while (s < text.Length && (text[s] == ' ' || text[s] == '\t')) s++;
            int e = s;
            if (e < text.Length && text[e] == '-') e++;
            while (e < text.Length && char.IsDigit(text[e])) e++;
            int v;
            return (e > s && int.TryParse(text.Substring(s, e - s), out v)) ? (int?)v : null;
        }

        private static void LoadState() {
            try {
                if (!File.Exists(StatePath)) return;
                string raw = File.ReadAllText(StatePath, Encoding.UTF8);
                string addrHex = ReadJsonString(raw, "RememberedAddr");
                ulong addr;
                if (!string.IsNullOrEmpty(addrHex) && ulong.TryParse(addrHex, System.Globalization.NumberStyles.HexNumber, null, out addr)) {
                    State.RememberedAddr = addr;
                }
                string id = ReadJsonString(raw, "RememberedId");
                if (!string.IsNullOrEmpty(id)) State.RememberedId = id;
                string nm = ReadJsonString(raw, "RememberedName");
                if (!string.IsNullOrEmpty(nm)) State.RememberedName = nm;
                string fw = ReadJsonString(raw, "Firmware");
                if (!string.IsNullOrEmpty(fw)) State.Firmware = fw;
                int? pt = ReadJsonInt(raw, "PenType");
                if (pt.HasValue && pt.Value >= 1 && pt.Value <= 6) State.PenType = pt.Value;
                int? mo = ReadJsonInt(raw, "ManualOverride");
                if (mo.HasValue && mo.Value >= -1 && mo.Value <= 6) State.ManualOverride = mo.Value;
            } catch {}
        }

        private static bool ReadChargerDocked() {
            try {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(ChargerStatusSubKey, false)) {
                    if (k != null) {
                        object v = k.GetValue("Attached");
                        if (v != null) return Convert.ToInt32(v) != 0;
                    }
                }
            } catch {}
            return false;
        }

        private static void ApplyTouchPenType(int penType) {
            if (penType < 0 || penType > 6) return;
            try {
                using (RegistryKey k = Registry.LocalMachine.CreateSubKey(TouchParamSubKey)) {
                    if (k == null) return;
                    object curObj = k.GetValue("PenType");
                    int cur = (curObj != null) ? Convert.ToInt32(curObj) : -1;
                    if (cur != penType) {
                        k.SetValue("PenType", penType, RegistryValueKind.DWord);
                        Note("set erhai_touch PenType=" + penType);
                    }
                }
            } catch (Exception ex) {
                Note("warn cannot write PenType=" + penType + ": " + ex.Message);
            }
        }

        private static byte[] BufferToBytes(IBuffer buf) {
            if (buf == null || buf.Length == 0) return new byte[0];
            using (DataReader dr = DataReader.FromBuffer(buf)) {
                byte[] data = new byte[buf.Length];
                dr.ReadBytes(data);
                return data;
            }
        }

        private static T AwaitOp<T>(IAsyncOperation<T> op, int timeoutMs) {
            if (op == null) throw new InvalidOperationException("Null IAsyncOperation");
            using (ManualResetEventSlim ev = new ManualResetEventSlim(false)) {
                AsyncStatus finalStatus = AsyncStatus.Started;
                op.Completed = (info, st) => {
                    finalStatus = st;
                    try { ev.Set(); } catch {}
                };
                if (!ev.Wait(timeoutMs)) {
                    try { op.Cancel(); } catch {}
                    throw new TimeoutException("WinRT async timeout (" + timeoutMs + "ms)");
                }
                if (finalStatus == AsyncStatus.Error) {
                    throw new InvalidOperationException("WinRT async failed: " + op.ErrorCode);
                }
                if (finalStatus == AsyncStatus.Canceled) {
                    throw new OperationCanceledException("WinRT async canceled");
                }
                return op.GetResults();
            }
        }

        private static void OnCommandValueChanged(GattCharacteristic sender, GattValueChangedEventArgs args) {
            try {
                IBuffer buf = args.CharacteristicValue;
                if (buf == null || buf.Length == 0) return;
                byte[] bytes = BufferToBytes(buf);
                string fw = PenProtocol.ParseFirmwareNotify(bytes);
                bool changed = false;
                int newEffective = -1;
                lock (StateLock) {
                    State.NotifyCount++;
                    if (!string.IsNullOrEmpty(fw)) {
                        int mapped = PenProtocol.PenTypeForFirmware(fw);
                        if (mapped > 0 && (State.Firmware != fw || State.PenType != mapped)) {
                            State.Firmware = fw;
                            State.PenType = mapped;
                            newEffective = PenProtocol.EffectiveScanType(State.Docked, State.ManualOverride, State.PenType);
                            changed = true;
                        }
                    }
                }
                if (changed) {
                    Note("notify firmware='" + fw + "' -> PenType=" + newEffective);
                    ApplyTouchPenType(newEffective);
                    SaveState();
                }
            } catch (Exception ex) {
                Note("notify err: " + ex.Message);
            }
        }

        private static void OnAdvertisementReceived(BluetoothLEAdvertisementWatcher sender, BluetoothLEAdvertisementReceivedEventArgs args) {
            try {
                bool linked, docked;
                ulong remAddr;
                lock (StateLock) {
                    linked = State.Linked;
                    docked = State.Docked;
                    remAddr = State.RememberedAddr;
                }
                if (linked || docked) return;
                string localName = (args.Advertisement != null) ? args.Advertisement.LocalName : null;
                bool match = (remAddr != 0 && args.BluetoothAddress == remAddr) || PenProtocol.IsCandidateName(localName);
                if (!match && args.Advertisement != null && args.Advertisement.ServiceUuids != null) {
                    foreach (Guid g in args.Advertisement.ServiceUuids) {
                        if (g == PenProtocol.PenServiceUuid) { match = true; break; }
                    }
                }
                if (!match) return;
                DateTime last;
                if (AdvCooldown.TryGetValue(args.BluetoothAddress, out last) && (DateTime.UtcNow - last).TotalSeconds < 6) {
                    return;
                }
                AdvCooldown[args.BluetoothAddress] = DateTime.UtcNow;
                AdvCandidates.Enqueue(Tuple.Create(args.BluetoothAddress, localName ?? ""));
            } catch {}
        }

        private static string _lastWatcherErr = "";

        private static void OnWatcherStopped(BluetoothLEAdvertisementWatcher sender, BluetoothLEAdvertisementWatcherStoppedEventArgs args) {
            lock (StateLock) {
                State.AdvWatcherRunning = false;
                if (args != null && args.Error != BluetoothError.Success) {
                    State.LastError = "AdvWatcher stopped: " + args.Error;
                }
            }
            SaveState();
        }

        private static void StartAdvWatcher(bool silentRetry) {
            try {
                if (_watcher != null) {
                    try { _watcher.Received -= OnAdvertisementReceived; } catch {}
                    try { _watcher.Stopped -= OnWatcherStopped; } catch {}
                    try { _watcher.Stop(); } catch {}
                    _watcher = null;
                }
                _watcher = new BluetoothLEAdvertisementWatcher();
                _watcher.ScanningMode = BluetoothLEScanningMode.Active;
                _watcher.Received += OnAdvertisementReceived;
                _watcher.Stopped += OnWatcherStopped;
                _watcher.Start();
                bool started = (_watcher.Status == BluetoothLEAdvertisementWatcherStatus.Started);
                lock (StateLock) {
                    State.AdvWatcherRunning = started;
                    if (started) State.LastError = "";
                }
                if (started) {
                    _lastWatcherErr = "";
                    Note("BLE AdvertisementWatcher started (status=" + _watcher.Status + ")");
                    SaveState();
                }
            } catch (Exception ex) {
                string msg = "AdvWatcher: " + ex.Message;
                lock (StateLock) { State.AdvWatcherRunning = false; State.LastError = msg; }
                if (!silentRetry || _lastWatcherErr != msg) {
                    _lastWatcherErr = msg;
                    Note("BLE AdvertisementWatcher waiting for Bluetooth radio: " + ex.Message);
                    SaveState();
                }
            }
        }

        private static void DisconnectCurrentPen() {
            try {
                if (_cmdChar != null) _cmdChar.ValueChanged -= OnCommandValueChanged;
            } catch {}
            _cmdChar = null;
            try { if (_penSvc != null) _penSvc.Dispose(); } catch {}
            _penSvc = null;
            try { if (_infoSvc != null) _infoSvc.Dispose(); } catch {}
            _infoSvc = null;
            try { if (_bleDev != null) _bleDev.Dispose(); } catch {}
            _bleDev = null;
            lock (StateLock) { State.Linked = false; }
        }

        private static bool WriteGattFrame(GattCharacteristic ch, byte[] frame) {
            if (ch == null || frame == null) return false;
            DataWriter dw = new DataWriter();
            dw.WriteBytes(frame);
            GattCommunicationStatus st = AwaitOp(
                ch.WriteValueAsync(dw.DetachBuffer(), GattWriteOption.WriteWithResponse), 5000);
            if (st == GattCommunicationStatus.Success) {
                lock (StateLock) { State.Acknowledged++; }
                return true;
            }
            return false;
        }

        private static void SendPenActivation(bool askFw) {
            bool docked;
            int effType;
            bool hasFw;
            lock (StateLock) {
                docked = State.Docked;
                effType = PenProtocol.EffectiveScanType(State.Docked, State.ManualOverride, State.PenType);
                hasFw = !string.IsNullOrEmpty(State.Firmware);
            }
            ApplyTouchPenType(effType);
            if (_cmdChar == null) return;
            try {
                if (docked) {
                    bool ok = WriteGattFrame(_cmdChar, PenProtocol.FrameDocked);
                    Note("sent kPenDocked ok=" + ok);
                } else {
                    bool ok1 = WriteGattFrame(_cmdChar, PenProtocol.FrameStart);
                    bool ok2 = WriteGattFrame(_cmdChar, PenProtocol.FrameLifted);
                    Note("sent kPenStart(" + ok1 + ") + kPenLifted(" + ok2 + ") PenType=" + effType);
                    if (askFw && !hasFw) {
                        bool ok3 = WriteGattFrame(_cmdChar, PenProtocol.FrameAskFirmware);
                        Note("sent kPenAskFirmware ok=" + ok3);
                    }
                }
            } catch (Exception ex) {
                lock (StateLock) { State.LastError = ex.Message; }
                Note("write error: " + ex.Message);
            }
        }

        private static bool ConnectPenDevice(BluetoothLEDevice dev, string hintName) {
            if (dev == null) return false;
            DisconnectCurrentPen();
            try {
                GattDeviceServicesResult svcRes = AwaitOp(dev.GetGattServicesForUuidAsync(PenProtocol.PenServiceUuid), 6000);
                if (svcRes.Status != GattCommunicationStatus.Success || svcRes.Services.Count == 0) {
                    dev.Dispose();
                    return false;
                }
                GattDeviceService penSvc = svcRes.Services[0];
                GattCharacteristicsResult chrRes = AwaitOp(penSvc.GetCharacteristicsForUuidAsync(PenProtocol.PenCommandUuid), 6000);
                if (chrRes.Status != GattCommunicationStatus.Success || chrRes.Characteristics.Count == 0) {
                    penSvc.Dispose();
                    dev.Dispose();
                    return false;
                }
                GattCharacteristic cmdChar = chrRes.Characteristics[0];
                cmdChar.ValueChanged += OnCommandValueChanged;
                try {
                    AwaitOp(cmdChar.WriteClientCharacteristicConfigurationDescriptorAsync(
                        GattClientCharacteristicConfigurationDescriptorValue.Notify), 4000);
                } catch {}

                string fwText = "";
                GattDeviceService infoSvc = null;
                try {
                    GattDeviceServicesResult disRes = AwaitOp(dev.GetGattServicesForUuidAsync(PenProtocol.DeviceInfoUuid), 4000);
                    if (disRes.Status == GattCommunicationStatus.Success && disRes.Services.Count > 0) {
                        infoSvc = disRes.Services[0];
                        GattCharacteristicsResult fwRes = AwaitOp(infoSvc.GetCharacteristicsForUuidAsync(PenProtocol.FirmwareRevUuid), 4000);
                        if (fwRes.Status == GattCommunicationStatus.Success && fwRes.Characteristics.Count > 0) {
                            GattReadResult valRes = AwaitOp(fwRes.Characteristics[0].ReadValueAsync(), 4000);
                            if (valRes.Status == GattCommunicationStatus.Success && valRes.Value != null && valRes.Value.Length > 0) {
                                byte[] bytes = BufferToBytes(valRes.Value);
                                fwText = Encoding.UTF8.GetString(bytes).Trim('\0', ' ', '\r', '\n');
                            }
                        }
                    }
                } catch {}

                _bleDev = dev;
                _penSvc = penSvc;
                _infoSvc = infoSvc;
                _cmdChar = cmdChar;

                lock (StateLock) {
                    State.RememberedAddr = dev.BluetoothAddress;
                    State.RememberedId = dev.DeviceId ?? "";
                    State.RememberedName = !string.IsNullOrEmpty(hintName) ? hintName : (!string.IsNullOrEmpty(dev.Name) ? dev.Name : "Active Stylus");
                    State.Linked = true;
                    State.Stage = "ready";
                    State.LastError = "";
                    if (!string.IsNullOrEmpty(fwText)) {
                        int mapped = PenProtocol.PenTypeForFirmware(fwText);
                        if (mapped > 0) {
                            State.Firmware = fwText;
                            State.PenType = mapped;
                        }
                    }
                }
                Note("connected pen='" + State.RememberedName + "' addr=" + dev.BluetoothAddress.ToString("X12") +
                     " fw='" + State.Firmware + "' type=" + State.PenType);
                SendPenActivation(true);
                SaveState();
                return true;
            } catch (Exception ex) {
                lock (StateLock) { State.LastError = ex.Message; }
                DisconnectCurrentPen();
                SaveState();
                return false;
            }
        }

        private static bool ConnectByAddress(ulong addr, string hintName) {
            if (addr == 0) return false;
            try {
                BluetoothLEDevice dev = AwaitOp(BluetoothLEDevice.FromBluetoothAddressAsync(addr), 6000);
                return ConnectPenDevice(dev, hintName);
            } catch {
                return false;
            }
        }

        private static bool ConnectById(string devId, string hintName) {
            if (string.IsNullOrEmpty(devId)) return false;
            try {
                BluetoothLEDevice dev = AwaitOp(BluetoothLEDevice.FromIdAsync(devId), 6000);
                return ConnectPenDevice(dev, hintName);
            } catch {
                return false;
            }
        }

        private static Tuple<string, string> FindPairedOrCachedCandidate() {
            try {
                string remId;
                lock (StateLock) { remId = State.RememberedId; }
                bool[] states = new bool[] { true, false };
                for (int i = 0; i < states.Length; i++) {
                    string sel = BluetoothLEDevice.GetDeviceSelectorFromPairingState(states[i]);
                    DeviceInformationCollection devs = AwaitOp(DeviceInformation.FindAllAsync(sel), 4000);
                    foreach (DeviceInformation d in devs) {
                        if ((!string.IsNullOrEmpty(remId) && d.Id == remId) || PenProtocol.IsCandidateName(d.Name)) {
                            return Tuple.Create(d.Id, d.Name ?? "");
                        }
                    }
                }
            } catch {}
            return null;
        }

        private static int RunSelfTest() {
            int fail = 0;
            Action<bool, string> chk = (cond, name) => {
                if (!cond) { fail++; Console.WriteLine("FAIL: " + name); }
            };
            chk(PenProtocol.IsCandidateName("OnePlus Pencil Pro"), "cand OnePlus Pencil Pro");
            chk(PenProtocol.IsCandidateName("OPPO Pencil 2"), "cand OPPO Pencil 2");
            chk(PenProtocol.IsCandidateName("OnePlus Stylo 2"), "cand OnePlus Stylo 2");
            chk(PenProtocol.IsCandidateName("OnePlus Pad Go 2 Stylo"), "cand Pad Go 2 Stylo");
            chk(PenProtocol.IsCandidateName("realme Pencil"), "cand realme Pencil");
            chk(!PenProtocol.IsCandidateName("Logitech MX Master"), "reject non-pen");
            chk(PenProtocol.PenTypeForFirmware("4857.01.02.03") == 1, "fw 4857->1");
            chk(PenProtocol.PenTypeForFirmware("4D45.02.00.01") == 2, "fw 4D45->2");
            chk(PenProtocol.PenTypeForFirmware("4D45.03.01.00") == 3, "fw 4D45.03->3");
            chk(PenProtocol.PenTypeForFirmware("5357.01.00.01") == 4, "fw 5357.01->4");
            chk(PenProtocol.PenTypeForFirmware("4D45.04.01.02") == 5, "fw 4D45.04->5");
            chk(PenProtocol.PenTypeForFirmware("4D45.05.00.09") == 6, "fw 4D45.05->6");
            chk(PenProtocol.PenTypeForFirmware("ABCD.01.00.00") == 1, "fw unknown hex->1");
            chk(PenProtocol.PenTypeForFirmware("invalid") == 0, "fw invalid->0");

            byte[] notifyFrame = new byte[] { 0x2C, 0x06, 0x01, 0x05, 0x4D, 0x45, 0x03, 0x02, 0x01 };
            string parsed = PenProtocol.ParseFirmwareNotify(notifyFrame);
            chk(parsed == "4D45.03.02.01", "notify parse 4D45.03.02.01");
            chk(PenProtocol.PenTypeForFirmware(parsed) == 3, "notify mapped->3");
            chk(PenProtocol.ParseFirmwareNotify(new byte[] { 0x2C, 0x90, 0x01, 0x01, 0x01 }) == null, "ignore kPenStart notify");
            chk(PenProtocol.EffectiveScanType(true, -1, 3) == 0, "docked->0");
            chk(PenProtocol.EffectiveScanType(false, -1, 3) == 3, "undocked auto->3");
            chk(PenProtocol.EffectiveScanType(false, 2, 3) == 2, "undocked manual->2");

            Console.WriteLine(fail == 0 ? "SELF_TEST_PASS (18/18)" : ("SELF_TEST_FAIL (" + fail + ")"));
            return fail == 0 ? 0 : 1;
        }

        [STAThread]
        public static int Main(string[] args) {
            if (args != null && args.Length > 0 && string.Equals(args[0], "--self-test", StringComparison.OrdinalIgnoreCase)) {
                return RunSelfTest();
            }

            bool createdNew = false;
            using (Mutex mtx = new Mutex(true, @"Local\ErhaiPenBridgeSupervisor", out createdNew)) {
                if (!createdNew) return 0;
                try {
                    LoadState();
                    State.Stage = "watching";
                    State.Docked = ReadChargerDocked();
                    Note("ErhaiPenBridge native WinRT daemon start (Docked=" + State.Docked + ")");
                    StartAdvWatcher(false);
                    SaveState();

                    DateTime lastChargerPoll = DateTime.MinValue;
                    DateTime lastFallbackScan = DateTime.MinValue;
                    DateTime lastWatcherRetry = DateTime.UtcNow;

                    while (true) {
                        DateTime now = DateTime.UtcNow;

                        /* 若蓝牙开关初始关闭或中途开关切换，每 8 秒自动静默重试拉起 BLE 广播监听，蓝牙一开即秒自愈 */
                        bool watchOk = (_watcher != null && _watcher.Status == BluetoothLEAdvertisementWatcherStatus.Started);
                        if (!watchOk && (now - lastWatcherRetry).TotalSeconds >= 8) {
                            lastWatcherRetry = now;
                            StartAdvWatcher(true);
                        }

                        if ((now - lastChargerPoll).TotalMilliseconds >= 1000) {
                            lastChargerPoll = now;
                            bool dockedNow = ReadChargerDocked();
                            bool changed = false;
                            lock (StateLock) {
                                if (dockedNow != State.Docked) {
                                    State.Docked = dockedNow;
                                    changed = true;
                                }
                            }
                            if (changed) {
                                Note("charger dock changed: Docked=" + dockedNow);
                                SendPenActivation(false);
                                if (!dockedNow) lastFallbackScan = DateTime.MinValue;
                                SaveState();
                            }
                        }

                        if (_bleDev != null && _bleDev.ConnectionStatus == BluetoothConnectionStatus.Disconnected) {
                            Note("pen disconnected, resuming discovery");
                            DisconnectCurrentPen();
                            lock (StateLock) { State.Stage = "watching"; }
                            SaveState();
                        }

                        bool linked, docked;
                        ulong remAddr;
                        string remId, remName;
                        lock (StateLock) {
                            linked = State.Linked;
                            docked = State.Docked;
                            remAddr = State.RememberedAddr;
                            remId = State.RememberedId;
                            remName = State.RememberedName;
                        }

                        if (!linked && !docked) {
                            Tuple<ulong, string> adv;
                            while (AdvCandidates.TryDequeue(out adv)) {
                                Note("adv candidate addr=" + adv.Item1.ToString("X12") + " name='" + adv.Item2 + "'");
                                if (ConnectByAddress(adv.Item1, adv.Item2)) {
                                    linked = true;
                                    break;
                                }
                            }
                        }

                        if (!linked && !docked && (now - lastFallbackScan).TotalSeconds >= 6) {
                            lastFallbackScan = now;
                            Tuple<string, string> cand = FindPairedOrCachedCandidate();
                            if (cand != null) {
                                Note("paired/cached candidate name='" + cand.Item2 + "'");
                                ConnectById(cand.Item1, cand.Item2);
                            } else if (remAddr != 0) {
                                ConnectByAddress(remAddr, remName);
                            } else if (!string.IsNullOrEmpty(remId)) {
                                ConnectById(remId, remName);
                            }
                        }

                        Thread.Sleep(400);
                    }
                } finally {
                    try { if (_watcher != null) _watcher.Stop(); } catch {}
                    DisconnectCurrentPen();
                }
            }
        }
    }
}
