//! USB 接收器和有线 HID 共用的兜底路径。专用协议返回子设备时不再显示接收器。

use super::{standard_power, vendors::make_snap};
use crate::types::{infer_device_type, BatteryDeviceSnapshot, DriverReading, LogicalHidDevice};

fn device_kind(dev: &LogicalHidDevice) -> Option<&'static str> {
    // 复合键鼠通常在 MI_00 暴露主功能，另一个接口可能只用于宏/多媒体键。
    let primary = dev
        .channels
        .iter()
        .filter(|ch| ch.usage_page == 1 && matches!(ch.usage, 2 | 4..=8))
        .min_by_key(|ch| (ch.interface_number, ch.usage));
    match infer_device_type(&dev.product_name, None).as_str() {
        "keyboard" => return Some("keyboard"),
        "mouse" => return Some("mouse"),
        "headset" => return Some("headset"),
        "controller" => return Some("controller"),
        _ => {}
    }
    match primary.map(|ch| ch.usage) {
        Some(6 | 7) => Some("keyboard"),
        Some(2) => Some("mouse"),
        Some(4 | 5 | 8) => Some("controller"),
        _ if dev
            .channels
            .iter()
            .any(|ch| matches!(ch.usage_page, 0x84 | 0x85)) =>
        {
            Some("battery")
        }
        _ => None,
    }
}

fn snapshot(
    dev: &LogicalHidDevice,
    reading: Option<DriverReading>,
) -> Option<BatteryDeviceSnapshot> {
    let kind = device_kind(dev);
    let (driver, level, charging) = match reading {
        Some(DriverReading {
            capacity: Some(level @ 0..=100),
            charging,
            ..
        }) => ("hid-power-page", level, charging),
        _ => {
            let level = dev
                .channels
                .iter()
                .find_map(|ch| ch.usb_capacity.filter(|&v| v <= 100))?;
            ("win-usb", level, false)
        }
    };
    let mut item = make_snap(dev, driver, kind, Some(level), charging, false);
    let name = dev.product_name.trim().to_ascii_lowercase();
    let receiver = name.contains("dongle") || name.contains("receiver") || name.contains("接收器");
    if name.is_empty()
        || matches!(
            name.as_str(),
            "usb receiver"
                | "usb dongle"
                | "2.4g receiver"
                | "2.4g wireless receiver"
                | "wireless receiver"
                | "usb keyboard"
                | "usb mouse"
                | "usb input device"
                | "usb composite device"
        )
    {
        let label = match kind {
            Some("keyboard") => "键盘",
            Some("mouse") => "鼠标",
            Some("controller") => "手柄",
            Some("headset") => "耳机",
            _ => "外设",
        };
        let connection = if receiver { "无线" } else { "USB " };
        item.name = format!("{connection}{label}");
        if !dev.manufacturer.is_empty() && !dev.manufacturer.eq_ignore_ascii_case("generic") {
            item.name.push_str(&format!(" · {}", dev.manufacturer));
        }
    }
    Some(item)
}

pub(super) fn probe(dev: &LogicalHidDevice) -> Option<BatteryDeviceSnapshot> {
    if !dev.channels.iter().any(|ch| ch.usb_instance.is_some()) {
        return None;
    }
    // XInput 已单独枚举游戏手柄，不能再为其兼容 HID 接口创建一行。
    if dev
        .channels
        .iter()
        .any(|ch| ch.path.to_ascii_lowercase().contains("&ig_"))
    {
        return None;
    }
    snapshot(dev, standard_power::probe(dev))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hid_win::group_hid_devices;
    use crate::types::HidChannel;

    fn channel(port: &str, interface_number: i32, usage: u16) -> HidChannel {
        HidChannel {
            vendor_id: 0x05ac,
            product_id: 0x024f,
            manufacturer: "HS6209".into(),
            product_name: "USB Dongle".into(),
            usage_page: 1,
            usage,
            interface_number,
            usb_instance: Some(format!("usb\\vid_05ac&pid_024f\\{port}")),
            ..Default::default()
        }
    }

    #[test]
    fn composite_receiver_without_a_battery_reading_is_hidden() {
        let mut vendor = channel("a", 2, 1);
        vendor.usage_page = 0xffb5;
        vendor.input_report_len = 8;
        vendor.output_report_len = 8;
        let devices = group_hid_devices(vec![
            vendor,
            channel("a", 2, 2),
            channel("a", 1, 6),
            channel("a", 0, 6),
            channel("b", 0, 2),
            channel("b", 1, 6),
        ]);
        assert_eq!(devices.len(), 2);
        for dev in &devices {
            assert!(snapshot(dev, None).is_none());
            assert!(snapshot(dev, Some(DriverReading::default())).is_none());
        }
    }

    #[test]
    fn composite_keyboard_with_reported_level_is_one_row() {
        let mut keyboard = channel("a", 0, 6);
        keyboard.usb_capacity = Some(100);
        let devices = group_hid_devices(vec![channel("a", 2, 2), keyboard]);
        assert_eq!(devices.len(), 1);
        let item = snapshot(&devices[0], None).unwrap();
        assert_eq!(item.name, "无线键盘 · HS6209");
        assert_eq!(item.device_type, "keyboard");
        assert_eq!(item.capacity, Some(100));
        assert!(!item.offline && !item.charging);
    }

    #[test]
    fn invalid_percentages_do_not_become_full_batteries() {
        let mut ch = channel("a", 0, 6);
        ch.usb_capacity = Some(255);
        let devices = group_hid_devices(vec![ch]);
        let reading = DriverReading {
            capacity: Some(101),
            charging: true,
            ..Default::default()
        };
        assert!(snapshot(&devices[0], Some(reading)).is_none());
    }

    #[test]
    fn wired_keyboard_preserves_real_zero_and_standard_report_priority() {
        let mut ch = channel("a", -1, 6);
        ch.product_name = "USB Keyboard".into();
        ch.usb_capacity = Some(0);
        let devices = group_hid_devices(vec![ch]);
        let dev = &devices[0];
        let item = snapshot(dev, None).unwrap();
        assert_eq!(item.capacity, Some(0));
        assert_eq!(item.driver_id, "win-usb");
        assert!(item.name.starts_with("USB 键盘"));
        let reading = DriverReading {
            capacity: Some(48),
            charging: true,
            ..Default::default()
        };
        let item = snapshot(dev, Some(reading)).unwrap();
        assert_eq!(item.driver_id, "hid-power-page");
        assert_eq!(item.capacity, Some(48));
        assert!(item.charging);
    }

    #[test]
    fn no_virtual_devices_or_vendor_only_rows() {
        let mut ch = channel("a", 0, 6);
        ch.usb_instance = None;
        assert!(probe(&group_hid_devices(vec![ch])[0]).is_none());
        let mut control = channel("a", 0, 1);
        control.usage_page = 0xffb5;
        let devices = group_hid_devices(vec![control]);
        assert!(snapshot(&devices[0], None).is_none());
    }
}
