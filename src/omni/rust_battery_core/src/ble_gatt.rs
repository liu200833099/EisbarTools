//! WinRT BLE GATT 电池服务 (0x180F / 0x2A19) 直读模块
//! 补齐 Windows PnP 未自动同步电量的蓝牙低功耗外设（鼠标/键盘/耳机）。

use crate::types::{infer_device_type, now_ms, BatteryDeviceSnapshot};
use std::collections::HashSet;
use windows::core::{GUID, PCWSTR};
use windows::Devices::Bluetooth::GenericAttributeProfile::{
    GattCharacteristicUuids, GattCommunicationStatus, GattServiceUuids,
};
use windows::Devices::Bluetooth::{BluetoothCacheMode, BluetoothLEDevice};
use windows::Storage::Streams::DataReader;
use windows::Win32::Devices::DeviceAndDriverInstallation::{
    CM_Get_DevNode_PropertyW, CM_Get_Device_ID_ListW, CM_Get_Device_ID_List_SizeW,
    CM_Locate_DevNodeW, CM_GETIDLIST_FILTER_CLASS, CM_GETIDLIST_FILTER_PRESENT,
    CM_LOCATE_DEVNODE_NORMAL, CR_SUCCESS,
};
use windows::Win32::Devices::Properties::{DEVPROPKEY, DEVPROPTYPE};

const BLUETOOTH_CLASS: &str = "{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}";
const DEVPKEY_FRIENDLY_NAME: DEVPROPKEY = DEVPROPKEY {
    fmtid: GUID::from_u128(0xB725F130_47EF_101A_A5F1_02608C9EEBAC),
    pid: 10,
};

fn to_wide_null(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

fn read_name(devinst: u32) -> String {
    let mut prop_type = DEVPROPTYPE(0);
    let mut size = 512u32;
    let mut buf = vec![0u8; size as usize];
    let rc = unsafe {
        CM_Get_DevNode_PropertyW(
            devinst,
            &DEVPKEY_FRIENDLY_NAME,
            &mut prop_type,
            Some(buf.as_mut_ptr()),
            &mut size,
            0,
        )
    };
    if rc != CR_SUCCESS {
        return String::new();
    }
    let u16s: Vec<u16> = buf[..size as usize]
        .chunks_exact(2)
        .map(|c| u16::from_le_bytes([c[0], c[1]]))
        .collect();
    let end = u16s.iter().position(|&c| c == 0).unwrap_or(u16s.len());
    String::from_utf16_lossy(&u16s[..end]).trim().to_string()
}

fn extract_ble_mac(instance_id: &str) -> Option<(String, u64)> {
    let upper = instance_id.to_uppercase();
    if !upper.starts_with("BTHLE\\DEV_") {
        return None;
    }
    let after = &upper["BTHLE\\DEV_".len()..];
    let hex: String = after
        .chars()
        .take_while(|c| c.is_ascii_hexdigit())
        .collect();
    if hex.len() != 12 {
        return None;
    }
    let addr = u64::from_str_radix(&hex, 16).ok()?;
    Some((hex, addr))
}

fn read_ble_gatt_battery(addr: u64) -> Option<u8> {
    let device = BluetoothLEDevice::FromBluetoothAddressAsync(addr)
        .ok()?
        .get()
        .ok()?;
    let services_res = device
        .GetGattServicesForUuidAsync(GattServiceUuids::Battery().ok()?)
        .ok()?
        .get()
        .ok()?;
    if services_res.Status().ok()? != GattCommunicationStatus::Success {
        return None;
    }
    let services = services_res.Services().ok()?;
    let char_uuid = GattCharacteristicUuids::BatteryLevel().ok()?;
    for svc in services {
        let chars_res = svc
            .GetCharacteristicsForUuidWithCacheModeAsync(char_uuid, BluetoothCacheMode::Uncached)
            .ok()?
            .get()
            .ok()?;
        if chars_res.Status().ok()? != GattCommunicationStatus::Success {
            continue;
        }
        let chars = chars_res.Characteristics().ok()?;
        for ch in chars {
            let val_res = ch
                .ReadValueWithCacheModeAsync(BluetoothCacheMode::Uncached)
                .ok()?
                .get()
                .ok()?;
            if val_res.Status().ok()? != GattCommunicationStatus::Success {
                continue;
            }
            let buf = val_res.Value().ok()?;
            if buf.Length().ok()? < 1 {
                continue;
            }
            let reader = DataReader::FromBuffer(&buf).ok()?;
            let level = reader.ReadByte().ok()?;
            if level <= 100 {
                return Some(level);
            }
        }
    }
    None
}

/// 扫描尚未由 Windows PnP 上报电量的在线 BLE 外设
pub fn scan_ble_gatt_batteries(skip_macs: &HashSet<String>) -> Vec<BatteryDeviceSnapshot> {
    let mut results = Vec::new();
    let filter = to_wide_null(BLUETOOTH_CLASS);
    let flags = CM_GETIDLIST_FILTER_CLASS | CM_GETIDLIST_FILTER_PRESENT;
    let mut len = 0u32;
    if unsafe { CM_Get_Device_ID_List_SizeW(&mut len, PCWSTR(filter.as_ptr()), flags) }
        != CR_SUCCESS
        || len == 0
    {
        return results;
    }
    let mut buf = vec![0u16; len as usize];
    if unsafe { CM_Get_Device_ID_ListW(PCWSTR(filter.as_ptr()), &mut buf, flags) } != CR_SUCCESS {
        return results;
    }

    let mut seen = HashSet::new();
    let mut start = 0usize;
    let ts = now_ms();
    for (i, &c) in buf.iter().enumerate() {
        if c == 0 {
            if i > start {
                let id = String::from_utf16_lossy(&buf[start..i]);
                if let Some((mac, addr)) = extract_ble_mac(&id) {
                    if !skip_macs.contains(&mac) && seen.insert(mac.clone()) {
                        let wid = to_wide_null(&id);
                        let mut node = 0u32;
                        let name = if unsafe {
                            CM_Locate_DevNodeW(
                                &mut node,
                                PCWSTR(wid.as_ptr()),
                                CM_LOCATE_DEVNODE_NORMAL,
                            )
                        } == CR_SUCCESS
                        {
                            read_name(node)
                        } else {
                            String::new()
                        };
                        if let Some(level) = read_ble_gatt_battery(addr) {
                            let display_name = if name.is_empty() {
                                format!("BLE 外设 {}", mac)
                            } else {
                                name
                            };
                            results.push(BatteryDeviceSnapshot {
                                id: format!("ble:{}", mac),
                                device_type: infer_device_type(&display_name, None),
                                name: display_name,
                                transport: "ble".into(),
                                driver_id: "ble-gatt".into(),
                                capacity: Some(level),
                                charging: false,
                                offline: false,
                                voltage_mv: None,
                                vendor_id: None,
                                product_id: None,
                                read_at_ms: ts,
                            });
                        }
                    }
                }
            }
            start = i + 1;
        }
    }
    results
}
