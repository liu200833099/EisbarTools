//! Logitech HID++ 2.0 & Lightspeed/Bolt/Unifying 接收器协议驱动
//! 完整复刻 BatteryHub 的 lightspeed.js + hidpp.js 逻辑：
//! - 通过接收器 HID++ 1.0 寄存器 0xB5 拆分子设备（获取槽位、无线 PID、设备名称、设备类型）
//! - 依次尝试 0x1004 (Unified Battery)、0x1000 (Battery Status)、0x1001 (Battery Voltage + 电压曲线)

use crate::hid_win::HidHandle;
use crate::types::{
    infer_device_type, now_ms, percent_from_voltage, BatteryDeviceSnapshot, HidChannel,
    LogicalHidDevice,
};
use std::time::{Duration, Instant};

pub const LOGITECH_VID: u16 = 0x046d;
const SHORT_REPORT: u8 = 0x10;
const LONG_REPORT: u8 = 0x11;
const LONG_LEN: usize = 20;
const SOFTWARE_ID: u8 = 0x0b;
const ROOT_INDEX: u8 = 0x00;
const ERROR_INDEX: u8 = 0xff;
const OLD_ERROR_INDEX: u8 = 0x8f;
const DIRECT_INDEX: u8 = 0xff;
const GET_LONG_REGISTER: u8 = 0x83;
const PAIRING_REGISTER: u8 = 0xb5;

const UNIFIED_BATTERY: u16 = 0x1004;
const BATTERY_STATUS: u16 = 0x1000;
const BATTERY_VOLTAGE: u16 = 0x1001;

const CELL_CURVE: &[(u16, u8)] = &[
    (4190, 100),
    (4060, 90),
    (3980, 80),
    (3920, 70),
    (3870, 60),
    (3830, 50),
    (3790, 40),
    (3760, 30),
    (3730, 20),
    (3690, 10),
    (3500, 0),
];

#[derive(Debug, Clone)]
struct PairedSlot {
    slot: u8,
    wpid: u16,
    kind: u8,
    name: String,
}

fn find_long_channel(dev: &LogicalHidDevice) -> Option<&HidChannel> {
    let find = |page: u16, usage: u16| {
        dev.channels
            .iter()
            .find(|c| c.usage_page == page && c.usage == usage)
    };
    find(0xff00, 0x02)
        .or_else(|| find(0xff43, 0x0202))
        .or_else(|| find(0xff43, 0x0302))
}

fn find_short_channel(dev: &LogicalHidDevice) -> Option<&HidChannel> {
    dev.channels
        .iter()
        .find(|c| c.usage_page == 0xff00 && c.usage == 0x01)
}

pub fn matches(dev: &LogicalHidDevice) -> bool {
    dev.vendor_id == LOGITECH_VID && find_long_channel(dev).is_some()
}

fn build_long_req(device_idx: u8, feature_idx: u8, func: u8, params: &[u8]) -> [u8; LONG_LEN] {
    let mut buf = [0u8; LONG_LEN];
    buf[0] = LONG_REPORT;
    buf[1] = device_idx;
    buf[2] = feature_idx;
    buf[3] = (func << 4) | SOFTWARE_ID;
    for (i, &b) in params.iter().take(LONG_LEN - 4).enumerate() {
        buf[4 + i] = b;
    }
    buf
}

fn hidpp_call(
    long_h: &HidHandle,
    device_idx: u8,
    feature_idx: u8,
    func: u8,
    params: &[u8],
) -> Result<Vec<u8>, String> {
    let req = build_long_req(device_idx, feature_idx, func, params);
    let expected_fn_sw = (func << 4) | SOFTWARE_ID;
    long_h.exchange(&req, 420, |frame| {
        if frame.len() < 6 || frame[1] != device_idx {
            return Ok(None);
        }
        if frame[2] == ERROR_INDEX || frame[2] == OLD_ERROR_INDEX {
            if frame[3] != feature_idx || frame[4] != expected_fn_sw {
                return Ok(None);
            }
            if frame[2] == OLD_ERROR_INDEX && matches!(frame[5], 0x04 | 0x08 | 0x09) {
                return Err("offline".into());
            }
            return Err(format!("refused:{}", frame[5]));
        }
        if frame[2] != feature_idx || frame[3] != expected_fn_sw {
            return Ok(None);
        }
        Ok(Some(frame[4..].to_vec()))
    })
}

fn query_feature_index(long_h: &HidHandle, device_idx: u8, feature: u16) -> Result<u8, String> {
    let params = hidpp_call(
        long_h,
        device_idx,
        ROOT_INDEX,
        0,
        &[(feature >> 8) as u8, (feature & 0xff) as u8],
    )?;
    Ok(params.first().copied().unwrap_or(0))
}

fn parse_unified(p: &[u8]) -> Option<(u8, bool, Option<u16>)> {
    if p.len() < 3 {
        return None;
    }
    let mut cap = p[0];
    if cap == 0 {
        let levels = [(8u8, 100u8), (4, 50), (2, 20), (1, 5)];
        if let Some((_, v)) = levels.iter().find(|(bit, _)| (p[1] & bit) != 0) {
            cap = *v;
        }
    }
    let full = p[2] == 3;
    let charging = p[2] == 1 || p[2] == 2 || full;
    let final_cap = if full { 100 } else { cap.min(100) };
    if final_cap == 0 && !charging {
        return None;
    }
    Some((final_cap, charging, None))
}

fn parse_status(p: &[u8]) -> Option<(u8, bool, Option<u16>)> {
    if p.len() < 3 {
        return None;
    }
    let full = p[2] == 3;
    let charging = matches!(p[2], 1 | 2 | 3 | 4);
    let cap = if full { 100 } else { p[0].min(100) };
    if cap == 0 && !charging {
        return None;
    }
    Some((cap, charging, None))
}

fn parse_voltage(p: &[u8]) -> Option<(u8, bool, Option<u16>)> {
    if p.len() < 3 {
        return None;
    }
    let mv = ((p[0] as u16) << 8) | (p[1] as u16);
    if mv < 2500 || mv > 5500 {
        return None;
    }
    let charging = (p[2] & 0x80) != 0 && (p[2] & 0x07) < 2;
    let cap = if charging && (p[2] & 0x07) == 1 {
        100
    } else {
        percent_from_voltage(mv, CELL_CURVE)
    };
    Some((cap, charging, Some(mv)))
}

fn read_slot_battery(
    long_h: &HidHandle,
    device_idx: u8,
) -> Result<(u8, bool, Option<u16>), String> {
    let mut last_err = String::from("no-battery-feature");
    for attempt in 0..2 {
        if attempt > 0 {
            std::thread::sleep(Duration::from_millis(60));
        }
        // 1. 0x1004 Unified Battery
        match query_feature_index(long_h, device_idx, UNIFIED_BATTERY) {
            Ok(idx) if idx > 0 => {
                if let Ok(p) = hidpp_call(long_h, device_idx, idx, 1, &[]) {
                    if let Some(r) = parse_unified(&p) {
                        return Ok(r);
                    }
                }
            }
            Err(e) if e == "offline" => return Err(e),
            Err(e) => last_err = e,
            _ => {}
        }
        // 2. 0x1000 Battery Status
        match query_feature_index(long_h, device_idx, BATTERY_STATUS) {
            Ok(idx) if idx > 0 => {
                if let Ok(p) = hidpp_call(long_h, device_idx, idx, 0, &[]) {
                    if let Some(r) = parse_status(&p) {
                        return Ok(r);
                    }
                }
            }
            Err(e) if e == "offline" => return Err(e),
            Err(e) => last_err = e,
            _ => {}
        }
        // 3. 0x1001 Battery Voltage
        match query_feature_index(long_h, device_idx, BATTERY_VOLTAGE) {
            Ok(idx) if idx > 0 => {
                if let Ok(p) = hidpp_call(long_h, device_idx, idx, 0, &[]) {
                    if let Some(r) = parse_voltage(&p) {
                        return Ok(r);
                    }
                }
            }
            Err(e) if e == "offline" => return Err(e),
            Err(e) => last_err = e,
            _ => {}
        }
    }
    Err(last_err)
}

/// 枚举 Lightspeed / Unifying / Bolt 接收器上已配对的槽位（0xB5 寄存器）
fn scan_receiver_pairings(short_h: &HidHandle, long_h: &HidHandle) -> Vec<PairedSlot> {
    let mut paired = Vec::new();
    let ask_reg = |sub: u8| -> Option<Vec<u8>> {
        short_h.drain_input();
        long_h.drain_input();
        let req = [
            SHORT_REPORT,
            DIRECT_INDEX,
            GET_LONG_REGISTER,
            PAIRING_REGISTER,
            sub,
            0,
            0,
        ];
        if short_h.write_report(&req, 200).is_err() {
            return None;
        }
        let deadline = Instant::now() + Duration::from_millis(350);
        while Instant::now() < deadline {
            if let Ok(Some(f)) = long_h.read_timeout(45) {
                if f.len() >= 12
                    && f[0] == LONG_REPORT
                    && f[1] == DIRECT_INDEX
                    && f[2] == GET_LONG_REGISTER
                    && f[3] == PAIRING_REGISTER
                    && f[4] == sub
                {
                    return Some(f[4..].to_vec());
                }
            }
            if let Ok(Some(f)) = short_h.read_timeout(20) {
                if f.len() >= 6
                    && f[0] == SHORT_REPORT
                    && f[1] == DIRECT_INDEX
                    && f[2] == OLD_ERROR_INDEX
                    && f[3] == GET_LONG_REGISTER
                    && f[4] == PAIRING_REGISTER
                {
                    return None;
                }
            }
        }
        None
    };

    for slot in 1..=6u8 {
        if let Some(p) = ask_reg(0x20 + slot - 1) {
            if p.len() >= 8 {
                let wpid = ((p[3] as u16) << 8) | (p[4] as u16);
                if wpid == 0 {
                    continue;
                }
                let kind = p[7];
                let mut name = String::new();
                if let Some(np) = ask_reg(0x40 + slot - 1) {
                    if np.len() >= 2 {
                        let nlen = (np[1] as usize).min(np.len() - 2);
                        if nlen > 0 {
                            name = String::from_utf8_lossy(&np[2..2 + nlen]).trim().to_string();
                        }
                    }
                }
                if name.is_empty() {
                    name = match kind {
                        1 => "Logitech 无线键盘".into(),
                        2 => "Logitech 无线鼠标".into(),
                        _ => format!("Logitech 设备 {:04X}", wpid),
                    };
                }
                paired.push(PairedSlot {
                    slot,
                    wpid,
                    kind,
                    name,
                });
            }
        }
    }
    paired
}

/// 读取一个 Logitech HID++ 逻辑设备（若是多设备接收器，自动拆分为各配对子设备）
pub fn probe_logitech(dev: &LogicalHidDevice) -> Vec<BatteryDeviceSnapshot> {
    let mut out = Vec::new();
    let Some(long_ch) = find_long_channel(dev) else {
        return out;
    };
    let Ok(long_h) = HidHandle::open(long_ch) else {
        return out;
    };
    let ts = now_ms();

    // 若为 Lightspeed/Unifying 接收器且带短包通道，先查 0xB5 配对表
    let is_multi_receiver = matches!(dev.product_id, 0xc547 | 0xc52b | 0xc548 | 0xc534);
    if is_multi_receiver {
        if let Some(short_ch) = find_short_channel(dev) {
            if let Ok(short_h) = HidHandle::open(short_ch) {
                let slots = scan_receiver_pairings(&short_h, &long_h);
                if !slots.is_empty() {
                    for p in slots {
                        let hint = match p.kind {
                            1 => Some("keyboard"),
                            2 => Some("mouse"),
                            _ => None,
                        };
                        match read_slot_battery(&long_h, p.slot) {
                            Ok((cap, charging, mv)) => {
                                out.push(BatteryDeviceSnapshot {
                                    id: format!("logi:{:04x}:{:04x}", dev.product_id, p.wpid),
                                    device_type: infer_device_type(&p.name, hint),
                                    name: p.name,
                                    transport: "hid".into(),
                                    driver_id: "hidpp".into(),
                                    capacity: Some(cap),
                                    charging,
                                    offline: false,
                                    voltage_mv: mv,
                                    vendor_id: Some(dev.vendor_id),
                                    product_id: Some(p.wpid),
                                    read_at_ms: ts,
                                });
                            }
                            Err(_) => {
                                // 设备已配对但当前处于深度睡眠/关机，展示为离线
                                out.push(BatteryDeviceSnapshot {
                                    id: format!("logi:{:04x}:{:04x}", dev.product_id, p.wpid),
                                    device_type: infer_device_type(&p.name, hint),
                                    name: p.name,
                                    transport: "hid".into(),
                                    driver_id: "hidpp".into(),
                                    capacity: None,
                                    charging: false,
                                    offline: true,
                                    voltage_mv: None,
                                    vendor_id: Some(dev.vendor_id),
                                    product_id: Some(p.wpid),
                                    read_at_ms: ts,
                                });
                            }
                        }
                    }
                    return out;
                }
            }
        }
    }

    // 单设备直连或常规槽位扫描（0xFF 或 1..=6）
    let candidate_slots: &[u8] = if dev.product_name.to_lowercase().contains("receiver") {
        &[1, 2, 3, 4, 5, 6]
    } else {
        &[DIRECT_INDEX, 1, 2, 3, 4, 5, 6]
    };

    for &slot in candidate_slots {
        if let Ok((cap, charging, mv)) = read_slot_battery(&long_h, slot) {
            let name = if dev.product_name.is_empty() {
                format!("Logitech {:04X}", dev.product_id)
            } else {
                dev.product_name.clone()
            };
            out.push(BatteryDeviceSnapshot {
                id: format!("logi:{:04x}:slot{}", dev.product_id, slot),
                device_type: infer_device_type(&name, None),
                name,
                transport: "hid".into(),
                driver_id: "hidpp".into(),
                capacity: Some(cap),
                charging,
                offline: false,
                voltage_mv: mv,
                vendor_id: Some(dev.vendor_id),
                product_id: Some(dev.product_id),
                read_at_ms: ts,
            });
            break;
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_parse_unified_and_voltage() {
        assert_eq!(parse_unified(&[85, 0, 0]), Some((85, false, None)));
        assert_eq!(parse_unified(&[0, 4, 1]), Some((50, true, None)));
        assert_eq!(parse_unified(&[98, 8, 3]), Some((100, true, None)));
        let (pct, chg, mv) = parse_voltage(&[0x0F, 0x8C, 0x00]).unwrap(); // 3980mV -> 80%
        assert_eq!(mv, Some(3980));
        assert_eq!(pct, 80);
        assert!(!chg);
    }
}
