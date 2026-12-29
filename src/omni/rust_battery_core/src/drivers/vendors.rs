//! 多厂商无线外设 HID 电量协议集合（对应 BatteryHub 全系列驱动）
//! 涵盖：Razer、Sony DualSense/DualShock/INZONE/Pulse3D、Nintendo、Flydigi、8BitDo、
//! Steam、ASUS ROG Omni、Corsair、SteelSeries、ATK、MCHOSE、Darmoshark、Rapoo、Ajazz、Akko、
//! Cherry、Kysona、Bloody、Sinowealth、Compx 及标准 HID 电池页。

use crate::hid_win::HidHandle;
use crate::types::{
    infer_device_type, now_ms, BatteryDeviceSnapshot, HidChannel, LogicalHidDevice,
};
use std::thread;
use std::time::Duration;

fn find_channel<'a>(
    dev: &'a LogicalHidDevice,
    page: u16,
    usage: Option<u16>,
) -> Option<&'a HidChannel> {
    dev.channels
        .iter()
        .find(|c| c.usage_page == page && usage.map_or(true, |u| c.usage == u))
}

fn find_vendor_channels(dev: &LogicalHidDevice) -> Vec<&HidChannel> {
    let mut list: Vec<&HidChannel> = dev
        .channels
        .iter()
        .filter(|c| c.usage_page >= 0xff00)
        .collect();
    list.sort_by_key(|c| (c.interface_number, c.usage_page, c.usage));
    list
}

pub(super) fn make_snap(
    dev: &LogicalHidDevice,
    driver_id: &str,
    hint: Option<&str>,
    cap: Option<u8>,
    charging: bool,
    offline: bool,
) -> BatteryDeviceSnapshot {
    let name = if dev.product_name.is_empty() {
        format!("{:04X}:{:04X}", dev.vendor_id, dev.product_id)
    } else {
        dev.product_name.clone()
    };
    BatteryDeviceSnapshot {
        id: dev.id.clone(),
        device_type: infer_device_type(&name, hint),
        name,
        transport: "hid".into(),
        driver_id: driver_id.into(),
        capacity: cap.filter(|&level| level <= 100),
        charging,
        offline,
        voltage_mv: None,
        vendor_id: Some(dev.vendor_id),
        product_id: Some(dev.product_id),
        read_at_ms: now_ms(),
    }
}

// ---------- 1. Razer (OpenRazer 90 字节 Feature Report + XOR 校验) ----------

const RAZER_VID: u16 = 0x1532;

fn razer_tx_id(pid: u16) -> Option<u8> {
    // 来源于 BatteryHub razer-devices.js + OpenRazer
    match pid {
        // 0x1F 族（多数无线接收器与新鼠标/键盘）
        0x007a | 0x007b | 0x007c | 0x007d | 0x0083 | 0x0084 | 0x0086 | 0x0088 | 0x008f | 0x0090
        | 0x0094 | 0x0095 | 0x0096 | 0x0098 | 0x0099 | 0x009a | 0x009c | 0x009e | 0x00a1
        | 0x00a3 | 0x00a4 | 0x00a5 | 0x00a6 | 0x00a7 | 0x00a8 | 0x00aa | 0x00ab | 0x00b0
        | 0x00b1 | 0x00b2 | 0x00b3 | 0x00b6 | 0x00b7 | 0x00b8 | 0x00b9 | 0x00ba | 0x00bb
        | 0x00bc | 0x00bd | 0x00be | 0x00bf | 0x00c0 | 0x00c1 | 0x00c2 | 0x00c3 | 0x00c4
        | 0x00c5 | 0x025a | 0x025c | 0x025e | 0x026c | 0x026d | 0x0271 | 0x0272 | 0x028d
        | 0x029c | 0x02a1 => Some(0x1f),
        // 0x3F 族（旧款 Mamba / Lancehead 等）
        0x0045 | 0x0046 | 0x0059 | 0x005a | 0x006f | 0x0070 | 0x0072 | 0x0073 => Some(0x3f),
        _ => None,
    }
}

fn build_razer_feature(tx_id: u8, cmd_id: u8) -> [u8; 91] {
    let mut pkt = [0u8; 91]; // pkt[0] = report_id 0x00; pkt[1..91] = 90B payload
    pkt[2] = tx_id;
    pkt[6] = 0x02;
    pkt[7] = 0x07; // CLASS_MISC
    pkt[8] = cmd_id;
    let mut crc = 0u8;
    for b in &pkt[3..89] {
        crc ^= *b;
    }
    pkt[89] = crc;
    pkt
}

fn razer_ask(h: &HidHandle, tx_id: u8, cmd_id: u8) -> Result<[u8; 80], String> {
    let req = build_razer_feature(tx_id, cmd_id);
    h.send_feature_report(&req)?;
    for _ in 0..8 {
        thread::sleep(Duration::from_millis(35));
        let raw = h.get_feature_report(0x00, 91)?;
        if raw.len() < 91 {
            continue;
        }
        let r = &raw[1..91];
        if r[0] == 0x00 || r[0] == 0x01 {
            continue;
        }
        if r[0] == 0x04 && r[6] == 0x07 && r[7] == cmd_id {
            return Err("offline".into());
        }
        if r[0] == 0x02 && r[6] == 0x07 && r[7] == cmd_id {
            let mut args = [0u8; 80];
            args.copy_from_slice(&r[8..88]);
            return Ok(args);
        }
        return Err("rejected".into());
    }
    Err("timeout".into())
}

fn probe_razer(dev: &LogicalHidDevice) -> Option<BatteryDeviceSnapshot> {
    let tx_id = razer_tx_id(dev.product_id)?;
    let mut ordered: Vec<&HidChannel> = dev.channels.iter().collect();
    ordered.sort_by_key(|c| {
        (
            c.interface_number,
            !(c.usage_page == 0x01 && c.usage == 0x02),
        )
    });
    for ch in ordered {
        let Ok(h) = HidHandle::open(ch) else { continue };
        match razer_ask(&h, tx_id, 0x80) {
            Ok(level) => {
                if level[1] == 0 {
                    return Some(make_snap(dev, "razer", None, None, false, true));
                }
                let cap = ((level[1] as u32 * 100 + 127) / 255).min(100) as u8;
                let charging = razer_ask(&h, tx_id, 0x84)
                    .map(|a| a[1] != 0)
                    .unwrap_or(false);
                return Some(make_snap(dev, "razer", None, Some(cap), charging, false));
            }
            Err(e) if e == "offline" => {
                return Some(make_snap(dev, "razer", None, None, false, true));
            }
            _ => continue,
        }
    }
    None
}

// ---------- 2. Sony PlayStation (DualSense / DualShock 4) ----------

const SONY_VID: u16 = 0x054c;

fn probe_sony(dev: &LogicalHidDevice) -> Option<BatteryDeviceSnapshot> {
    let is_ds5 = matches!(dev.product_id, 0x0ce6 | 0x0df2);
    let is_ds4 = matches!(dev.product_id, 0x05c4 | 0x09cc | 0x0ba0);
    if !is_ds5 && !is_ds4 {
        return None;
    }
    let ch = find_channel(dev, 0x01, Some(0x05))?;
    let h = HidHandle::open(ch).ok()?;
    for _ in 0..8 {
        if let Ok(Some(f)) = h.read_timeout(80) {
            if is_ds5 {
                // USB report 0x01 (byte 53) 或 BT report 0x31 (byte 54)
                let idx = if f.first() == Some(&0x01) && f.len() > 53 {
                    Some(53)
                } else if f.first() == Some(&0x31) && f.len() > 54 {
                    Some(54)
                } else {
                    None
                };
                if let Some(i) = idx {
                    let level = (f[i] & 0x0f).min(10);
                    let state = (f[i] >> 4) & 0x0f;
                    let charging = state == 1;
                    let cap = if state == 2 {
                        100
                    } else {
                        ((level as u16 * 10) + 5).min(100) as u8
                    };
                    return Some(make_snap(
                        dev,
                        "playstation",
                        Some("controller"),
                        Some(cap),
                        charging,
                        false,
                    ));
                }
            } else if is_ds4 {
                let idx = if f.first() == Some(&0x01) && f.len() > 30 {
                    Some(30)
                } else if f.first() == Some(&0x11) && f.len() > 32 {
                    Some(32)
                } else {
                    None
                };
                if let Some(i) = idx {
                    let level = (f[i] & 0x0f).min(10);
                    let cable = (f[i] & 0x10) != 0;
                    let cap = if cable && level >= 10 {
                        100
                    } else {
                        (level * 10).min(100)
                    };
                    return Some(make_snap(
                        dev,
                        "playstation",
                        Some("controller"),
                        Some(cap),
                        cable && cap < 100,
                        false,
                    ));
                }
            }
        }
    }
    None
}

// ---------- 3. Flydigi / 8BitDo / Nintendo 等主流手柄 ----------

fn probe_controllers(dev: &LogicalHidDevice) -> Option<BatteryDeviceSnapshot> {
    // Flydigi Vader / Apex
    if dev.vendor_id == 0x37d7 && matches!(dev.product_id, 0x2401 | 0x2501 | 0x2502) {
        let ch = find_channel(dev, 0xffa0, Some(0x01))?;
        let h = HidHandle::open(ch).ok()?;
        let rid = if dev.product_id == 0x2501 { 0x03 } else { 0x00 };
        let req = [rid, 0x5a, 0xa5, 0x01, 0x02, 0x03];
        if let Ok((cap, chg)) = h.exchange(&req, 600, |f| {
            let r = if f.len() > 12 && f[1] == 0x5a && f[2] == 0xa5 {
                &f[1..]
            } else {
                f
            };
            if r.len() < 12 || r[0] != 0x5a || r[1] != 0xa5 || r[2] != 0x01 {
                return Ok(None);
            }
            let st = r[11] >> 4;
            if st == 2 {
                return Ok(Some((100u8, false)));
            }
            if st <= 1 {
                let mult = if dev.product_id == 0x2502 { 10 } else { 20 };
                let lv = (r[11] & 0x0f).saturating_mul(mult).min(100);
                if lv >= 1 {
                    return Ok(Some((lv, st == 1)));
                }
            }
            Ok(None)
        }) {
            return Some(make_snap(
                dev,
                "controllers",
                Some("controller"),
                Some(cap),
                chg,
                false,
            ));
        }
    }

    // 8BitDo Ultimate 2/3 D-Input
    if dev.vendor_id == 0x2dc8 && matches!(dev.product_id, 0x6011 | 0x6012 | 0x202f) {
        let ch = find_channel(dev, 0x01, Some(0x05))?;
        let h = HidHandle::open(ch).ok()?;
        for _ in 0..8 {
            if let Ok(Some(f)) = h.read_timeout(80) {
                if f.len() >= 15 && matches!(f[0], 0x01 | 0x03 | 0x04) {
                    let lv = f[14] & 0x7f;
                    if (1..=100).contains(&lv) {
                        let chg = lv < 100 && (f[14] & 0x80) != 0;
                        return Some(make_snap(
                            dev,
                            "controllers",
                            Some("controller"),
                            Some(lv),
                            chg,
                            false,
                        ));
                    }
                }
            }
        }
    }

    // Nintendo Switch Pro / Joy-Con (Input Report 0x30 / 0x21 byte 2 high nibble)
    if dev.vendor_id == 0x057e && matches!(dev.product_id, 0x2006 | 0x2007 | 0x2009) {
        let ch = find_channel(dev, 0x01, Some(0x05))?;
        let h = HidHandle::open(ch).ok()?;
        for _ in 0..8 {
            if let Ok(Some(f)) = h.read_timeout(80) {
                if f.len() >= 3 && matches!(f[0], 0x21 | 0x30 | 0x31) {
                    let b = f[2] >> 4;
                    let charging = (b & 1) != 0;
                    let cap = match b >> 1 {
                        4 => 100,
                        3 => 75,
                        2 => 50,
                        1 => 25,
                        _ => 5,
                    };
                    return Some(make_snap(
                        dev,
                        "nintendo",
                        Some("controller"),
                        Some(cap),
                        charging,
                        false,
                    ));
                }
            }
        }
    }

    None
}

// ---------- 4. 国产高频外设与通用协议族 (ATK / MCHOSE / Ajazz / SteelSeries / ROG / 标准 HID 电池页) ----------

fn probe_vendor_table(dev: &LogicalHidDevice) -> Option<BatteryDeviceSnapshot> {
    // 4.1 ASUS ROG Omni (0x0B05)
    if dev.vendor_id == 0x0b05 {
        for ch in find_vendor_channels(dev) {
            let Ok(h) = HidHandle::open(ch) else { continue };
            let mut req = [0u8; 65];
            req[0] = 0x00;
            req[1] = 0x12;
            req[2] = 0x07;
            if let Ok((cap, chg)) = h.exchange(&req, 350, |f| {
                let r = if f.len() > 6 && f[1] == 0x12 && f[2] == 0x07 {
                    &f[1..]
                } else {
                    f
                };
                if r.len() >= 6 && r[0] == 0x12 && r[1] == 0x07 && r[4] >= 1 && r[4] <= 100 {
                    return Ok(Some((r[4], r[3] == 1)));
                }
                Ok(None)
            }) {
                return Some(make_snap(dev, "rog-omni", None, Some(cap), chg, false));
            }
        }
    }

    // 4.2 MCHOSE MC 耳机协议 (55 AA 01 00 01 00 01 0B)
    if matches!(dev.vendor_id, 0x3554 | 0x373b) {
        for ch in find_vendor_channels(dev) {
            let Ok(h) = HidHandle::open(ch) else { continue };
            let mut req = [0u8; 64];
            req[..9].copy_from_slice(&[0x55, 0xaa, 0x01, 0x00, 0x01, 0x00, 0x01, 0x0b, 0x00]);
            if let Ok(res) = h.exchange(&req, 350, |f| {
                if f.len() >= 10 && f[0] == 0x55 && f[1] == 0xaa && f[5] == 0x00 {
                    let ok_cmd = (f[6] == 0x01 && f[7] == 0x0b) || (f[6] == 0x04 && f[7] == 0x22);
                    if ok_cmd {
                        if f[8] == 0 {
                            return Ok(Some(None));
                        }
                        return Ok(Some(Some(((f[9] & 0x7f).min(100), (f[9] & 0x80) != 0))));
                    }
                }
                Ok(None)
            }) {
                return match res {
                    Some((cap, chg)) => Some(make_snap(dev, "mchose", None, Some(cap), chg, false)),
                    None => Some(make_snap(dev, "mchose", None, None, false, true)),
                };
            }
        }
    }

    // 4.3 SteelSeries Arctis / Nova / Rival (0x1038)
    if dev.vendor_id == 0x1038 {
        for ch in find_vendor_channels(dev) {
            let Ok(h) = HidHandle::open(ch) else { continue };
            let req = [0x00u8, 0xb0];
            if let Ok((cap, chg)) = h.exchange(&req, 300, |f| {
                if f.len() >= 5 && (f[0] == 0xb0 || f[1] == 0xb0) {
                    let o = if f[0] == 0xb0 { 0 } else { 1 };
                    let level = f[o + 2];
                    if (1..=100).contains(&level) {
                        return Ok(Some((level, f[o + 3] == 1)));
                    }
                }
                Ok(None)
            }) {
                return Some(make_snap(dev, "steelseries", None, Some(cap), chg, false));
            }
        }
    }

    // 4.4 Akko / Wobkey / Telink / Cherry 0xFF1C/0x0092 族
    if let Some(ch) = find_channel(dev, 0xff1c, Some(0x0092)) {
        if let Ok(h) = HidHandle::open(ch) {
            let reqs: &[[u8; 8]] = if dev.vendor_id == 0x046a {
                &[
                    [0x04, 0x72, 0x00, 0x1a, 0x03, 0x00, 0x00, 0x55],
                    [0x04, 0x00, 0x00, 0x1a, 0x06, 0, 0, 0],
                ]
            } else {
                &[
                    [0x04, 0x00, 0x00, 0x1a, 0x06, 0, 0, 0],
                    [0x04, 0x20, 0x00, 0x1a, 0x06, 0, 0, 0],
                ]
            };
            for req in reqs {
                if let Ok(res) = h.exchange(req, 500, |f| {
                    if f.len() >= 10 && f[0] == 0x04 && f[3] == 0x1a && f[8] <= 100 {
                        if f[8] == 0 {
                            return Ok(Some(None));
                        }
                        return Ok(Some(Some((f[8], f[9] == 1))));
                    }
                    Ok(None)
                }) {
                    return match res {
                        Some((cap, chg)) => {
                            Some(make_snap(dev, "akko", None, Some(cap), chg, false))
                        }
                        None => Some(make_snap(dev, "akko", None, None, false, true)),
                    };
                }
            }
        }
    }

    // 4.5 Darmoshark (0x248A, 0x008C/0x0001 Feature Report 0x51, 21B)
    if dev.vendor_id == 0x248a
        && matches!(dev.product_id, 0xff10 | 0xff12 | 0xff18 | 0xff30 | 0xff31)
    {
        if let Some(ch) = find_channel(dev, 0x008c, Some(0x0001)) {
            if let Ok(h) = HidHandle::open(ch) {
                if matches!(dev.product_id, 0xff30 | 0xff31) {
                    let mut init = [0u8; 21];
                    init[0] = 0x51;
                    init[1] = 0x03;
                    let _ = h.send_feature_report(&init);
                    thread::sleep(Duration::from_millis(60));
                }
                let mut req = [0u8; 21];
                req[0] = 0x51;
                req[1] = 0x06;
                for _ in 0..2 {
                    if h.send_feature_report(&req).is_ok() {
                        thread::sleep(Duration::from_millis(80));
                        if let Ok(f) = h.get_feature_report(0x51, 21) {
                            if f.len() >= 12
                                && f[0] == 0x51
                                && f[1] == 0x06
                                && f[2] == 1
                                && (1..=100).contains(&f[11])
                            {
                                return Some(make_snap(
                                    dev,
                                    "darmoshark",
                                    Some("mouse"),
                                    Some(f[11]),
                                    false,
                                    false,
                                ));
                            }
                        }
                    }
                }
            }
        }
    }

    // 4.6 Rapoo VT 二代 / MT760 (0x24AE, 0xFF00/0x0002 + 0x000E)
    if dev.vendor_id == 0x24ae
        && matches!(
            dev.product_id,
            0x1413 | 0x1417 | 0x14a1 | 0x14a9 | 0x4613 | 0x46a1 | 0x186a
        )
    {
        if let Some(status_ch) = find_channel(dev, 0xff00, Some(0x0002)) {
            if let Ok(sh) = HidHandle::open(status_ch) {
                if dev.product_id != 0x186a {
                    if let Some(cmd_ch) = find_channel(dev, 0xff00, Some(0x000e)) {
                        if let Ok(ch_h) = HidHandle::open(cmd_ch) {
                            let mut unlock = [0u8; 33];
                            unlock[0] = 0x06;
                            unlock[1] = 0xa5;
                            unlock[2] = 0xa3;
                            let _ = ch_h.write_report(&unlock, 200);
                        }
                    }
                }
                for _ in 0..8 {
                    if let Ok(Some(f)) = sh.read_timeout(120) {
                        if f.len() >= 7
                            && f[0] == 0xbb
                            && f[1] == 0xb0
                            && f[5] == 1
                            && (1..=100).contains(&f[6])
                        {
                            return Some(make_snap(
                                dev,
                                "rapoo",
                                Some("mouse"),
                                Some(f[6]),
                                false,
                                false,
                            ));
                        }
                        if f.len() >= 9
                            && f[0] == 0x07
                            && matches!(f[1] & 0xf0, 0x10 | 0x20)
                            && (2..=100).contains(&f[8])
                        {
                            return Some(make_snap(
                                dev,
                                "rapoo",
                                Some("mouse"),
                                Some(f[8]),
                                (f[7] & 0x02) != 0,
                                false,
                            ));
                        }
                    }
                }
            }
        }
    }

    // 4.7 Corsair NXP (0x1B1C:0x1B50, 0xFFC2/0x0003)
    if dev.vendor_id == 0x1b1c && dev.product_id == 0x1b50 {
        if let Some(ch) = find_channel(dev, 0xffc2, Some(0x0003)) {
            if let Ok(h) = HidHandle::open(ch) {
                let req = [0x0eu8, 0x50];
                if let Ok((cap, chg)) = h.exchange(&req, 500, |f| {
                    if f.len() >= 6
                        && f[0] == 0x0e
                        && f[1] == 0x50
                        && (1..=4).contains(&f[4])
                        && (1..=3).contains(&f[5])
                    {
                        let levels = [0u8, 15, 30, 50, 100];
                        return Ok(Some((levels[f[4] as usize], f[5] == 2)));
                    }
                    Ok(None)
                }) {
                    return Some(make_snap(
                        dev,
                        "corsair-nxp",
                        Some("keyboard"),
                        Some(cap),
                        chg,
                        false,
                    ));
                }
            }
        }
    }

    // 京造 HS6209 的 B5 01 在充电、拔线、唤醒后均返回 0x38，无法验证其为电量。
    // FFB5:0001 的 B5 05 94 和 B5 67 也没有通用百分比字段，仅使用标准电量来源。

    // 4.8.1 ATK Holtek 1K/8K Nano Dongle (0x373B: 10F0/10F1/1178, 0xFF10/0x0001)
    if dev.vendor_id == 0x373b && matches!(dev.product_id, 0x10f0 | 0x10f1 | 0x1178) {
        if let Some(ch) = find_channel(dev, 0xff10, Some(0x0001)) {
            if let Ok(h) = HidHandle::open(ch) {
                h.drain_input();
                let req = [0x00u8, 0x82, 0, 0, 0, 0, 0, 0, 0];
                if h.send_feature_report(&req).is_ok() {
                    for _ in 0..8 {
                        if let Ok(Some(f)) = h.read_timeout(120) {
                            if f.len() >= 9 && f[0] == 0x82 {
                                if f.len() >= 10 && f[9] == 0 {
                                    return Some(make_snap(
                                        dev,
                                        "atk-holtek",
                                        Some("mouse"),
                                        None,
                                        false,
                                        true,
                                    ));
                                }
                                let lv = f[8] & 0x7f;
                                if (1..=100).contains(&lv) {
                                    return Some(make_snap(
                                        dev,
                                        "atk-holtek",
                                        Some("mouse"),
                                        Some(lv),
                                        f[8] >= 0x80,
                                        false,
                                    ));
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // 4.8.2 Bloody / A4Tech 无线鼠标 (0x1956, 0xFF02 + 0xFF01)
    if dev.vendor_id == 0x1956 {
        if let (Some(cmd_ch), Some(st_ch)) = (
            find_channel(dev, 0xff02, Some(0x0001)),
            find_channel(dev, 0xff01, Some(0x0001)),
        ) {
            if let (Ok(out_h), Ok(in_h)) = (HidHandle::open(cmd_ch), HidHandle::open(st_ch)) {
                in_h.drain_input();
                let _ = out_h.send_feature_report(&[0x00, 0x80, 0, 0, 0, 0, 0, 0, 0x7f]);
                let _ = out_h.send_feature_report(&[0x00, 0x80, 0xff, 0, 0, 0, 0, 0, 0x80]);
                for _ in 0..8 {
                    if let Ok(Some(f)) = in_h.read_timeout(120) {
                        if f.len() >= 4 && f[0] == 0x06 && f[1] == 0x56 {
                            if f[2] == 0xff {
                                return Some(make_snap(
                                    dev,
                                    "bloody",
                                    Some("mouse"),
                                    None,
                                    false,
                                    true,
                                ));
                            }
                            if (1..=100).contains(&f[2]) {
                                return Some(make_snap(
                                    dev,
                                    "bloody",
                                    Some("mouse"),
                                    Some(f[2]),
                                    f[3] == 1 && f[2] < 100,
                                    false,
                                ));
                            }
                        }
                    }
                }
            }
        }
    }

    // 4.8.3 BenQ ZOWIE DW 4K (0x04A5: 0x800A / 0x800D, 0xFF03 + 0xFF04 电压曲线)
    if dev.vendor_id == 0x04a5 && matches!(dev.product_id, 0x800a | 0x800d) {
        if let (Some(cmd_ch), Some(rep_ch)) = (
            find_channel(dev, 0xff03, None),
            find_channel(dev, 0xff04, None),
        ) {
            if let (Ok(out_h), Ok(in_h)) = (HidHandle::open(cmd_ch), HidHandle::open(rep_ch)) {
                in_h.drain_input();
                let mut req = [0u8; 16];
                req[0] = 0x08;
                req[1] = 0xb4;
                req[2] = 0x15;
                if out_h.write_report(&req, 200).is_ok() {
                    const ZOWIE_CURVE: &[(u16, u8)] = &[
                        (4200, 100),
                        (4000, 75),
                        (3890, 50),
                        (3760, 25),
                        (3680, 10),
                        (3500, 0),
                    ];
                    for _ in 0..8 {
                        if let Ok(Some(f)) = in_h.read_timeout(120) {
                            if f.len() >= 5 && f[0] == 0x09 && f[1] != 0xe6 && f[4] == 0xc8 {
                                let mv = ((f[1] as u16) * 256 + (f[2] as u16)) * 10;
                                if mv == 0 {
                                    return Some(make_snap(
                                        dev,
                                        "zowie",
                                        Some("mouse"),
                                        None,
                                        false,
                                        true,
                                    ));
                                }
                                let pct = crate::types::percent_from_voltage(mv, ZOWIE_CURVE);
                                let chg = dev.product_id == 0x800d || mv >= 4250;
                                return Some(make_snap(
                                    dev,
                                    "zowie",
                                    Some("mouse"),
                                    Some(pct),
                                    chg,
                                    false,
                                ));
                            }
                        }
                    }
                }
            }
        }
    }

    // 4.8.4 Sony INZONE Buds / H5 / H9 II (0x054C: 0x0EC2 / 0x0EBF / 0x0FA8, 0xFF04)
    if dev.vendor_id == 0x054c && matches!(dev.product_id, 0x0ec2 | 0x0ebf | 0x0fa8) {
        if let Some(ch) = find_channel(dev, 0xff04, Some(0x0001))
            .or_else(|| find_channel(dev, 0xff04, Some(0x0002)))
        {
            if let Ok(h) = HidHandle::open(ch) {
                let mut req = [0u8; 64];
                let head = [
                    0x02u8, 0x0c, 0x01, 0x00, 0xfc, 0x08, 0x96, 0xc3, 0x41, 0x04, 0x01, 0x01, 0x40,
                ];
                req[..head.len()].copy_from_slice(&head);
                let csum: u8 = head[6..].iter().fold(0u8, |a, &b| a.wrapping_add(b));
                req[head.len()] = csum;
                if let Ok(res) = h.exchange(&req, 600, |f| {
                    if f.len() >= 16
                        && f[0] == 0x02
                        && f[9] == 0x04
                        && f[10] == 0x10
                        && f[11] == 0x01
                        && f[12] == 0x40
                    {
                        if dev.product_id == 0x0ec2 && f.len() >= 20 {
                            let mut vals = Vec::new();
                            if f[14] <= 100 {
                                vals.push(f[14]);
                            }
                            if f[16] <= 100 {
                                vals.push(f[16]);
                            }
                            if let Some(&min_v) = vals.iter().min() {
                                return Ok(Some((Some(min_v), false, false)));
                            }
                        } else if f[14] == 0xff {
                            return Ok(Some((None, false, true)));
                        } else if f[14] <= 100 {
                            return Ok(Some((Some(f[14]), f[13] != 0, false)));
                        }
                    }
                    Ok(None)
                }) {
                    return Some(make_snap(
                        dev,
                        "inzone",
                        Some("headset"),
                        res.0,
                        res.1,
                        res.2,
                    ));
                }
            }
        }
    }

    None
}

/// 按驱动优先级探测一个逻辑 HID 设备（按 BatteryHub index.js 顺序防 VID 碰撞）
pub fn probe_vendor_device(dev: &LogicalHidDevice) -> Vec<BatteryDeviceSnapshot> {
    if dev.vendor_id == super::hidpp::LOGITECH_VID && super::hidpp::matches(dev) {
        let devices = super::hidpp::probe_logitech(dev);
        if !devices.is_empty() {
            return devices;
        }
        return super::usb::probe(dev).into_iter().collect();
    }
    if dev.vendor_id == RAZER_VID {
        if let Some(s) = probe_razer(dev) {
            return vec![s];
        }
    }
    if dev.vendor_id == SONY_VID {
        if let Some(s) = probe_sony(dev) {
            return vec![s];
        }
    }
    if let Some(s) = probe_controllers(dev) {
        return vec![s];
    }
    if let Some(s) = probe_vendor_table(dev) {
        return vec![s];
    }
    super::usb::probe(dev).into_iter().collect()
}
