//! OmniTool 原生电量采集引擎（C ABI 导出 + 故障隔离 + 全通道扫描）

pub mod ble_gatt;
pub mod drivers;
pub mod hid_win;
pub mod system_power;
pub mod types;

use std::ffi::c_char;
use std::panic::{catch_unwind, AssertUnwindSafe};
use types::{BatteryDeviceSnapshot, HidInspectItem};

/// 执行一次完整的多通道电量扫描（系统电池 + Windows 蓝牙 + BLE GATT + XInput + HID 外设）
/// 每个子通道独立 catch_unwind，单设备异常绝不影响其他设备或宿主进程。
pub fn scan_all_devices(
    include_laptop: bool,
    include_ble_gatt: bool,
) -> Vec<BatteryDeviceSnapshot> {
    let mut all = Vec::new();

    if include_laptop {
        if let Ok(Some(lap)) = catch_unwind(system_power::scan_laptop_battery) {
            all.push(lap);
        }
    }

    let (bt_list, seen_macs) = catch_unwind(system_power::scan_windows_bluetooth_batteries)
        .unwrap_or_else(|_| (Vec::new(), std::collections::HashSet::new()));
    all.extend(bt_list);

    if include_ble_gatt {
        if let Ok(ble_list) = catch_unwind(AssertUnwindSafe(|| {
            ble_gatt::scan_ble_gatt_batteries(&seen_macs)
        })) {
            all.extend(ble_list);
        }
    }

    if let Ok(xinput_list) = catch_unwind(system_power::scan_xinput_controllers) {
        all.extend(xinput_list);
    }

    if let Ok(channels) = catch_unwind(hid_win::enumerate_hid_channels) {
        let grouped = hid_win::group_hid_devices(channels);
        for dev in grouped {
            if let Ok(snaps) = catch_unwind(AssertUnwindSafe(|| {
                drivers::vendors::probe_vendor_device(&dev)
            })) {
                all.extend(snaps);
            }
        }
    }

    // 只输出有电量的设备。无电量设备仍可通过独立的 HID 枚举接口检查。
    all.retain(|device| matches!(device.capacity, Some(0..=100)));
    // 稳定排序：在线且电量低的优先（符合 BatteryHub 默认紧迫度排序），离线排后
    all.sort_by(|a, b| {
        a.offline
            .cmp(&b.offline)
            .then_with(|| a.capacity.cmp(&b.capacity))
            .then_with(|| a.id.cmp(&b.id))
    });
    all
}

/// 枚举所有带供应商通道的 HID 设备，供前端「未知外设校准向导」使用
pub fn inspect_hid_devices() -> Vec<HidInspectItem> {
    let channels = catch_unwind(hid_win::enumerate_hid_channels).unwrap_or_default();
    let grouped = hid_win::group_hid_devices(channels);
    grouped
        .into_iter()
        .map(|d| HidInspectItem {
            vendor_id: d.vendor_id,
            product_id: d.product_id,
            product_name: d.product_name,
            manufacturer: d.manufacturer,
            channels: d.channels,
        })
        .collect()
}

fn write_json_to_c_buf(json: &str, out_buf: *mut c_char, out_cap: usize) -> i32 {
    if out_buf.is_null() || out_cap == 0 {
        return json.len() as i32;
    }
    let bytes = json.as_bytes();
    let copy_len = bytes.len().min(out_cap - 1);
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), out_buf as *mut u8, copy_len);
        *out_buf.add(copy_len) = 0;
    }
    copy_len as i32
}

/// C ABI：全量扫描无线外设与系统电池，写入 UTF-8 JSON 数组
#[no_mangle]
pub extern "C" fn bh_scan_devices_json(
    include_laptop: u8,
    include_ble_gatt: u8,
    out_buf: *mut c_char,
    out_cap: usize,
) -> i32 {
    let res = catch_unwind(|| {
        let list = scan_all_devices(include_laptop != 0, include_ble_gatt != 0);
        serde_json::to_string(&list).unwrap_or_else(|_| "[]".into())
    })
    .unwrap_or_else(|_| "[]".into());
    write_json_to_c_buf(&res, out_buf, out_cap)
}

/// C ABI：枚举本机 HID 通道用于设备校准向导
#[no_mangle]
pub extern "C" fn bh_inspect_hid_json(out_buf: *mut c_char, out_cap: usize) -> i32 {
    let res = catch_unwind(|| {
        let list = inspect_hid_devices();
        serde_json::to_string(&list).unwrap_or_else(|_| "[]".into())
    })
    .unwrap_or_else(|_| "[]".into());
    write_json_to_c_buf(&res, out_buf, out_cap)
}
