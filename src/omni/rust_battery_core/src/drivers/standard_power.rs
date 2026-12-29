//! 只读取 HID 描述符中声明的标准电量字段。顶层集合不一定是电池页，
//! 例如键盘也可以在 Feature 报告内声明 Generic Device/Battery Strength。

use crate::hid_win::HidHandle;
use crate::types::{DriverReading, HidChannel, LogicalHidDevice};
use windows::Win32::Devices::HumanInterfaceDevice::{
    HidD_FreePreparsedData, HidD_GetInputReport, HidD_GetPreparsedData, HidP_Feature, HidP_GetCaps,
    HidP_GetUsageValue, HidP_GetUsages, HidP_GetValueCaps, HidP_Input, HIDP_CAPS, HIDP_REPORT_TYPE,
    HIDP_STATUS_SUCCESS, HIDP_VALUE_CAPS, PHIDP_PREPARSED_DATA,
};

// USB HID Usage Tables 1.5, §9.2、§16.3.1、§31.4。
const BATTERY: u16 = 0x85;
const CHARGING: u16 = 0x44;
const CAPACITY_MODE: u16 = 0x2c;
const RELATIVE_CHARGE: u16 = 0x64;
const ABSOLUTE_CHARGE: u16 = 0x65;
const REMAINING_CAPACITY: u16 = 0x66;
const LEVELS: [(u16, u16); 5] = [
    (BATTERY, RELATIVE_CHARGE),
    (0x06, 0x20), // Generic Device/Battery Strength
    (0x0d, 0x3b), // Digitizer/Battery Strength
    (BATTERY, ABSOLUTE_CHARGE),
    (BATTERY, REMAINING_CAPACITY),
];

struct Descriptor(PHIDP_PREPARSED_DATA);

impl Drop for Descriptor {
    fn drop(&mut self) {
        unsafe {
            let _ = HidD_FreePreparsedData(self.0);
        }
    }
}

fn matches_usage(cap: &HIDP_VALUE_CAPS, page: u16, usage: u16) -> bool {
    if cap.UsagePage != page || !cap.IsAbsolute.as_bool() {
        return false;
    }
    // IsRange 指明 HIDP_VALUE_CAPS 联合体中的有效成员。
    unsafe {
        if cap.IsRange.as_bool() {
            let range = cap.Anonymous.Range;
            (range.UsageMin..=range.UsageMax).contains(&usage)
        } else {
            cap.ReportCount == 1 && cap.Anonymous.NotRange.Usage == usage
        }
    }
}

fn percentage(cap: &HIDP_VALUE_CAPS, usage: u16, raw: u32, mode: Option<u32>) -> Option<u8> {
    let min = cap.LogicalMin as i64;
    let max = cap.LogicalMax as i64;
    let value = raw as i64;
    if min < 0 || min >= max || !(min..=max).contains(&value) {
        return None; // 范围外的值可能是 Null，不能当作 0% 或 100%。
    }
    match (cap.UsagePage, usage) {
        (BATTERY, RELATIVE_CHARGE | ABSOLUTE_CHARGE) if raw <= 100 => Some(raw as u8),
        // Remaining Capacity 还可能用 mAh 或 mWh 表示，只有模式 2 才是百分比。
        (BATTERY, REMAINING_CAPACITY) if mode == Some(2) && raw <= 100 => Some(raw as u8),
        (0x06, 0x20) | (0x0d, 0x3b) => {
            let span = max - min;
            Some((((value - min) * 100 + span / 2) / span) as u8)
        }
        _ => None,
    }
}

fn allow_input(page: u16, usage: u16) -> bool {
    // 键盘和数字键盘仅允许查询 Feature，绝不请求按键输入报告。
    !matches!((page, usage), (1, 6 | 7) | (7, _))
}

fn matches_report(report: &[u8], id: u8, len: usize) -> bool {
    len >= 2 && report.len() == len && report[0] == id
}

fn read_level(
    handle: &HidHandle,
    descriptor: &Descriptor,
    kind: HIDP_REPORT_TYPE,
    cap: &HIDP_VALUE_CAPS,
    usage: u16,
    len: usize,
) -> Option<DriverReading> {
    let mut report = if kind == HidP_Feature {
        handle.get_feature_report(cap.ReportID, len).ok()?
    } else {
        // 查询特定报告的当前状态，不监听或消费输入队列。
        let mut buf = vec![0; len];
        buf[0] = cap.ReportID;
        if !unsafe { HidD_GetInputReport(handle.raw_handle(), buf.as_mut_ptr().cast(), len as u32) }
            .as_bool()
        {
            return None;
        }
        buf
    };
    if !matches_report(&report, cap.ReportID, len) {
        return None;
    }
    let value = |page, field| {
        let mut raw = 0;
        let status = unsafe {
            HidP_GetUsageValue(
                kind,
                page,
                cap.LinkCollection,
                field,
                &mut raw,
                descriptor.0,
                &report,
            )
        };
        (status == HIDP_STATUS_SUCCESS).then_some(raw)
    };
    let raw = value(cap.UsagePage, usage)?;
    let mode = if usage == REMAINING_CAPACITY {
        value(BATTERY, CAPACITY_MODE)
    } else {
        None
    };
    let capacity = percentage(cap, usage, raw, mode)?;
    // 充电标志也可能被解析为单比特按钮，仅在同一份报告中查找。
    let charging = match value(BATTERY, CHARGING) {
        Some(v) => v == 1,
        None => {
            let mut flags = [0u16; 32];
            let mut count = flags.len() as u32;
            let status = unsafe {
                HidP_GetUsages(
                    kind,
                    BATTERY,
                    cap.LinkCollection,
                    flags.as_mut_ptr(),
                    &mut count,
                    descriptor.0,
                    &mut report,
                )
            };
            status == HIDP_STATUS_SUCCESS && flags[..count as usize].contains(&CHARGING)
        }
    };
    Some(DriverReading {
        capacity: Some(capacity),
        charging,
        ..Default::default()
    })
}

fn probe_channel(channel: &HidChannel) -> Option<DriverReading> {
    if channel.feature_report_len < 2
        && (channel.input_report_len < 2 || !allow_input(channel.usage_page, channel.usage))
    {
        return None;
    }
    let handle = HidHandle::open(channel).ok()?;
    let mut data = PHIDP_PREPARSED_DATA::default();
    if !unsafe { HidD_GetPreparsedData(handle.raw_handle(), &mut data) }.as_bool() {
        return None;
    }
    let descriptor = Descriptor(data);
    let mut caps = HIDP_CAPS::default();
    if unsafe { HidP_GetCaps(data, &mut caps) } != HIDP_STATUS_SUCCESS {
        return None;
    }
    for (kind, len, mut count) in [
        (
            HidP_Feature,
            caps.FeatureReportByteLength,
            caps.NumberFeatureValueCaps,
        ),
        (
            HidP_Input,
            caps.InputReportByteLength,
            caps.NumberInputValueCaps,
        ),
    ] {
        if len < 2 || count == 0 {
            continue;
        }
        if kind == HidP_Input && !allow_input(caps.UsagePage, caps.Usage) {
            continue;
        }
        let mut fields = vec![HIDP_VALUE_CAPS::default(); count as usize];
        if unsafe { HidP_GetValueCaps(kind, fields.as_mut_ptr(), &mut count, data) }
            != HIDP_STATUS_SUCCESS
        {
            continue;
        }
        fields.truncate(count as usize);
        for (page, usage) in LEVELS {
            for field in fields.iter().filter(|c| matches_usage(c, page, usage)) {
                if let Some(reading) =
                    read_level(&handle, &descriptor, kind, field, usage, len as usize)
                {
                    return Some(reading);
                }
            }
        }
    }
    None
}

pub fn probe(dev: &LogicalHidDevice) -> Option<DriverReading> {
    dev.channels.iter().find_map(probe_channel)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn field(page: u16, usage: u16, max: i32) -> HIDP_VALUE_CAPS {
        let mut cap = HIDP_VALUE_CAPS {
            UsagePage: page,
            ReportID: 7,
            ReportCount: 1,
            LogicalMax: max,
            ..Default::default()
        };
        cap.IsAbsolute.0 = 1;
        cap.Anonymous.NotRange.Usage = usage;
        cap
    }

    #[test]
    fn rejects_keyboard_input_and_unexpected_reports() {
        assert!(!allow_input(1, 6));
        assert!(!allow_input(1, 7));
        assert!(!allow_input(7, 1));
        assert!(allow_input(0x84, 4));
        assert!(matches_report(&[7, 20], 7, 2));
        assert!(matches_report(&[0, 20], 0, 2));
        assert!(!matches_report(&[7, 20], 1, 2));
        assert!(!matches_report(&[7, 20], 7, 3));
        assert!(!matches_report(&[], 0, 0));
    }

    #[test]
    fn strength_scales_only_inside_the_declared_range() {
        let mut cap = field(6, 0x20, 255);
        assert_eq!(percentage(&cap, 0x20, 0, None), Some(0));
        assert_eq!(percentage(&cap, 0x20, 128, None), Some(50));
        assert_eq!(percentage(&cap, 0x20, 255, None), Some(100));
        cap.LogicalMin = 1;
        cap.LogicalMax = 5;
        assert_eq!(percentage(&cap, 0x20, 0, None), None);
        assert_eq!(percentage(&cap, 0x20, 2, None), Some(25));
        assert_eq!(percentage(&cap, 0x20, 255, None), None);
        cap.LogicalMax = 1;
        assert_eq!(percentage(&cap, 0x20, 1, None), None);
    }

    #[test]
    fn charge_fields_use_percent_and_remaining_capacity_requires_units() {
        let cap = field(BATTERY, RELATIVE_CHARGE, 255);
        assert_eq!(percentage(&cap, RELATIVE_CHARGE, 86, None), Some(86));
        assert_eq!(percentage(&cap, RELATIVE_CHARGE, 255, None), None);
        assert_eq!(percentage(&cap, REMAINING_CAPACITY, 70, Some(2)), Some(70));
        assert_eq!(percentage(&cap, REMAINING_CAPACITY, 70, Some(0)), None);
        assert_eq!(percentage(&cap, REMAINING_CAPACITY, 70, None), None);
        assert_eq!(percentage(&cap, 0x68, 70, None), None);
    }

    #[test]
    fn only_declared_absolute_fields_match() {
        let mut cap = field(BATTERY, RELATIVE_CHARGE, 100);
        assert!(matches_usage(&cap, BATTERY, RELATIVE_CHARGE));
        assert!(!matches_usage(&cap, 0x84, RELATIVE_CHARGE));
        assert!(!matches_usage(&cap, BATTERY, ABSOLUTE_CHARGE));
        cap.IsRange.0 = 1;
        cap.Anonymous.Range.UsageMin = 0x63;
        cap.Anonymous.Range.UsageMax = 0x65;
        assert!(matches_usage(&cap, BATTERY, RELATIVE_CHARGE));
        assert!(!matches_usage(&cap, BATTERY, REMAINING_CAPACITY));
        cap.IsAbsolute.0 = 0;
        assert!(!matches_usage(&cap, BATTERY, RELATIVE_CHARGE));
    }
}
