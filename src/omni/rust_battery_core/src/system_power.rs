//! 系统原生电量采集：
//! 1. 本机笔记本电池（GetSystemPowerStatus）
//! 2. Windows 已知蓝牙外设电量（cfgmgr32.dll 读 DEVPKEY 104EA319-6EE2-4701-BD47-8DDBF425BBE5:2）
//! 3. Xbox XInput 手柄电量（xinput1_4.dll）

use crate::types::{infer_device_type, now_ms, BatteryDeviceSnapshot};
use std::collections::{HashMap, HashSet};
use windows::core::{GUID, PCWSTR};
use windows::Win32::Devices::DeviceAndDriverInstallation::{
    CM_Get_DevNode_PropertyW, CM_Get_Device_ID_ListW, CM_Get_Device_ID_List_SizeW,
    CM_Locate_DevNodeW, CM_GETIDLIST_FILTER_CLASS, CM_GETIDLIST_FILTER_PRESENT,
    CM_LOCATE_DEVNODE_NORMAL, CR_SUCCESS,
};
use windows::Win32::Devices::Properties::{DEVPROPKEY, DEVPROPTYPE};
use windows::Win32::System::Power::{GetSystemPowerStatus, SYSTEM_POWER_STATUS};
use windows::Win32::UI::Input::XboxController::{
    XInputGetBatteryInformation, BATTERY_DEVTYPE_GAMEPAD, BATTERY_LEVEL_EMPTY, BATTERY_LEVEL_FULL,
    BATTERY_LEVEL_LOW, BATTERY_LEVEL_MEDIUM, BATTERY_TYPE_DISCONNECTED, BATTERY_TYPE_WIRED,
    XINPUT_BATTERY_INFORMATION,
};

const BLUETOOTH_CLASS: &str = "{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}";
const SYSTEM_CLASS: &str = "{4d36e97d-e325-11ce-bfc1-08002be10318}";
const KEYBOARD_CLASS: &str = "{4d36e96b-e325-11ce-bfc1-08002be10318}";
const MOUSE_CLASS: &str = "{4d36e96f-e325-11ce-bfc1-08002be10318}";

const DEVPKEY_BATTERY: DEVPROPKEY = DEVPROPKEY {
    fmtid: GUID::from_u128(0x104EA319_6EE2_4701_BD47_8DDBF425BBE5),
    pid: 2,
};
const DEVPKEY_BT_CONNECTED: DEVPROPKEY = DEVPROPKEY {
    fmtid: GUID::from_u128(0x83DA6326_97A6_4088_9453_A1923F573B29),
    pid: 15,
};
const DEVPKEY_FRIENDLY_NAME: DEVPROPKEY = DEVPROPKEY {
    fmtid: GUID::from_u128(0xB725F130_47EF_101A_A5F1_02608C9EEBAC),
    pid: 10,
};
const DEVPKEY_CONTAINER_ID: DEVPROPKEY = DEVPROPKEY {
    fmtid: GUID::from_u128(0x8C7ED206_3F8A_4827_B3AB_AE9E1FAEFC6C),
    pid: 2,
};

fn to_wide_null(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

fn list_device_ids(class_guid: &str) -> Vec<String> {
    let filter = to_wide_null(class_guid);
    let flags = CM_GETIDLIST_FILTER_CLASS | CM_GETIDLIST_FILTER_PRESENT;
    let mut len = 0u32;
    let rc = unsafe { CM_Get_Device_ID_List_SizeW(&mut len, PCWSTR(filter.as_ptr()), flags) };
    if rc != CR_SUCCESS || len == 0 {
        return Vec::new();
    }
    let mut buf = vec![0u16; len as usize];
    let rc = unsafe { CM_Get_Device_ID_ListW(PCWSTR(filter.as_ptr()), &mut buf, flags) };
    if rc != CR_SUCCESS {
        return Vec::new();
    }
    let mut result = Vec::new();
    let mut start = 0usize;
    for (i, &c) in buf.iter().enumerate() {
        if c == 0 {
            if i > start {
                result.push(String::from_utf16_lossy(&buf[start..i]));
            }
            start = i + 1;
        }
    }
    result
}

pub(crate) fn read_devnode_prop(devinst: u32, key: &DEVPROPKEY) -> Option<Vec<u8>> {
    let mut prop_type = DEVPROPTYPE(0);
    let mut size = 512u32;
    let mut buf = vec![0u8; size as usize];
    let rc = unsafe {
        CM_Get_DevNode_PropertyW(
            devinst,
            key,
            &mut prop_type,
            Some(buf.as_mut_ptr()),
            &mut size,
            0,
        )
    };
    if rc != CR_SUCCESS {
        return None;
    }
    buf.truncate(size as usize);
    Some(buf)
}

pub(crate) fn device_battery(devinst: u32) -> Option<u8> {
    match read_devnode_prop(devinst, &DEVPKEY_BATTERY)?.as_slice() {
        &[level @ 0..=100] => Some(level),
        _ => None,
    }
}

pub(crate) fn prop_to_string(raw: &[u8]) -> String {
    let u16s: Vec<u16> = raw
        .chunks_exact(2)
        .map(|c| u16::from_le_bytes([c[0], c[1]]))
        .collect();
    let end = u16s.iter().position(|&c| c == 0).unwrap_or(u16s.len());
    String::from_utf16_lossy(&u16s[..end]).trim().to_string()
}

fn extract_bt_mac(instance_id: &str) -> Option<String> {
    let upper = instance_id.to_uppercase();
    for marker in ["DEV_", "BLUETOOTHDEVICE_", "_"] {
        if let Some(pos) = upper.rfind(marker) {
            let tail = &upper[pos + marker.len()..];
            let hex_part: String = tail.chars().take_while(|c| c.is_ascii_hexdigit()).collect();
            if hex_part.len() == 12 {
                return Some(hex_part);
            }
        }
    }
    None
}

/// 采集本机笔记本电池（台式机无电池则返回 None）
pub fn scan_laptop_battery() -> Option<BatteryDeviceSnapshot> {
    let mut sps = SYSTEM_POWER_STATUS::default();
    if unsafe { GetSystemPowerStatus(&mut sps) }.is_err() {
        return None;
    }
    // BatteryFlag == 128 表示无系统电池；BatteryLifePercent == 255 表示未知
    if (sps.BatteryFlag & 128) != 0 || sps.BatteryLifePercent > 100 {
        return None;
    }
    let charging =
        (sps.ACLineStatus == 1) && (sps.BatteryLifePercent < 100 || (sps.BatteryFlag & 8) != 0);
    Some(BatteryDeviceSnapshot {
        id: "sys:laptop-battery".into(),
        name: "本机电池".into(),
        transport: "system".into(),
        device_type: "laptop".into(),
        driver_id: "system-power".into(),
        capacity: Some(sps.BatteryLifePercent),
        charging,
        offline: false,
        voltage_mv: None,
        vendor_id: None,
        product_id: None,
        read_at_ms: now_ms(),
    })
}

/// 采集 Windows PnP 已知的所有蓝牙外设电量（如 AirPods / Soundcore / 蓝牙鼠标 / 蓝牙键盘）
pub fn scan_windows_bluetooth_batteries() -> (Vec<BatteryDeviceSnapshot>, HashSet<String>) {
    let mut results = Vec::new();
    let mut seen_macs = HashSet::new();

    // 1. 按 ContainerId 预先记录物理设备是否含键盘/鼠标子类，精准判断蓝牙设备图标类型
    let mut container_kinds: HashMap<[u8; 16], u8> = HashMap::new();
    for (cls, bit) in [(KEYBOARD_CLASS, 1u8), (MOUSE_CLASS, 2u8)] {
        for id in list_device_ids(cls) {
            let wid = to_wide_null(&id);
            let mut node = 0u32;
            if unsafe {
                CM_Locate_DevNodeW(&mut node, PCWSTR(wid.as_ptr()), CM_LOCATE_DEVNODE_NORMAL)
            } != CR_SUCCESS
            {
                continue;
            }
            if let Some(c) = read_devnode_prop(node, &DEVPKEY_CONTAINER_ID) {
                if c.len() == 16 {
                    let mut arr = [0u8; 16];
                    arr.copy_from_slice(&c);
                    *container_kinds.entry(arr).or_insert(0) |= bit;
                }
            }
        }
    }

    // 2. 扫描 Bluetooth 与 System 类节点，读取蓝牙电量属性
    let mut by_container: HashMap<[u8; 16], (String, Option<u8>, bool, String)> = HashMap::new();
    for cls in [BLUETOOTH_CLASS, SYSTEM_CLASS] {
        for id in list_device_ids(cls) {
            let upper = id.to_uppercase();
            if !upper.starts_with("BTHENUM\\")
                && !upper.starts_with("BTHLE\\")
                && !upper.starts_with("BTHLEDEVICE\\")
            {
                continue;
            }
            let wid = to_wide_null(&id);
            let mut node = 0u32;
            if unsafe {
                CM_Locate_DevNodeW(&mut node, PCWSTR(wid.as_ptr()), CM_LOCATE_DEVNODE_NORMAL)
            } != CR_SUCCESS
            {
                continue;
            }
            let container = match read_devnode_prop(node, &DEVPKEY_CONTAINER_ID) {
                Some(c) if c.len() == 16 => {
                    let mut arr = [0u8; 16];
                    arr.copy_from_slice(&c);
                    arr
                }
                _ => continue,
            };

            let battery = device_battery(node);
            let connected = read_devnode_prop(node, &DEVPKEY_BT_CONNECTED)
                .and_then(|b| b.first().copied())
                .map(|v| v != 0)
                .unwrap_or(false);
            let name = read_devnode_prop(node, &DEVPKEY_FRIENDLY_NAME)
                .map(|b| prop_to_string(&b))
                .unwrap_or_default();
            let mac = extract_bt_mac(&id).unwrap_or_default();

            let entry = by_container
                .entry(container)
                .or_insert_with(|| (String::new(), None, false, String::new()));
            // 优先保留更干净的设备主名（过滤掉 Avrcp / Hands-Free AG Audio 等服务后缀）
            if !name.is_empty()
                && !name.contains("Avrcp")
                && !name.contains("通用属性")
                && !name.contains("访问配置文件")
                && !name.contains("Hands-Free")
                && !name.contains("音频网关")
                && (entry.0.is_empty() || name.len() < entry.0.len())
            {
                entry.0 = name;
            }
            if battery.is_some() {
                entry.1 = battery;
            }
            if connected {
                entry.2 = true;
            }
            if entry.3.is_empty() && !mac.is_empty() {
                entry.3 = mac;
            }
        }
    }

    let ts = now_ms();
    for (container, (name, battery, connected, mac)) in by_container {
        let Some(cap) = battery else {
            continue;
        };
        if !mac.is_empty() {
            seen_macs.insert(mac.clone());
        }
        let kind_bits = container_kinds.get(&container).copied().unwrap_or(0);
        let hint = if (kind_bits & 2) != 0 {
            Some("mouse")
        } else if (kind_bits & 1) != 0 {
            Some("keyboard")
        } else {
            None
        };
        let display_name = if name.is_empty() {
            format!("蓝牙设备 {}", if mac.is_empty() { "BT" } else { &mac })
        } else {
            name
        };
        let id = if !mac.is_empty() {
            format!("bt:{}", mac)
        } else {
            format!(
                "bt:{:02x}{:02x}{:02x}{:02x}",
                container[0], container[1], container[2], container[3]
            )
        };
        results.push(BatteryDeviceSnapshot {
            id,
            device_type: infer_device_type(&display_name, hint),
            name: display_name,
            transport: "bluetooth".into(),
            driver_id: "win-bluetooth".into(),
            capacity: Some(cap),
            charging: false,
            offline: !connected,
            voltage_mv: None,
            vendor_id: None,
            product_id: None,
            read_at_ms: ts,
        });
    }

    (results, seen_macs)
}

/// 采集 Xbox XInput 无线手柄电量
pub fn scan_xinput_controllers() -> Vec<BatteryDeviceSnapshot> {
    let mut out = Vec::new();
    let ts = now_ms();
    for user in 0..4u32 {
        let mut info = XINPUT_BATTERY_INFORMATION::default();
        let rc = unsafe { XInputGetBatteryInformation(user, BATTERY_DEVTYPE_GAMEPAD, &mut info) };
        if rc != 0 || info.BatteryType == BATTERY_TYPE_DISCONNECTED {
            continue;
        }
        let capacity = if info.BatteryType == BATTERY_TYPE_WIRED {
            // 有线表示供电方式，无法据此推断满电或充电状态。
            None
        } else {
            match info.BatteryLevel {
                BATTERY_LEVEL_FULL => Some(100),
                BATTERY_LEVEL_MEDIUM => Some(66),
                BATTERY_LEVEL_LOW => Some(33),
                BATTERY_LEVEL_EMPTY => Some(5),
                _ => None,
            }
        };
        out.push(BatteryDeviceSnapshot {
            id: format!("xinput:{}", user),
            name: format!("Xbox 手柄 #{}", user + 1),
            transport: "xinput".into(),
            driver_id: "xinput".into(),
            device_type: "controller".into(),
            capacity,
            charging: false,
            offline: false,
            voltage_mv: None,
            vendor_id: None,
            product_id: None,
            read_at_ms: ts,
        });
    }
    out
}
