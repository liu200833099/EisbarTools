//! 无线外设与系统电池核心数据模型

use serde::{Deserialize, Serialize};

/// 单个 HID 集合通道信息
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct HidChannel {
    pub path: String,
    pub vendor_id: u16,
    pub product_id: u16,
    pub usage_page: u16,
    pub usage: u16,
    pub input_report_len: u16,
    pub output_report_len: u16,
    pub feature_report_len: u16,
    pub interface_number: i32,
    pub product_name: String,
    pub manufacturer: String,
    pub serial_number: String,
    /// 实体 USB 父节点，所有复合接口共享。虚拟、I²C 和蓝牙 HID 无此项。
    #[serde(skip)]
    pub usb_instance: Option<String>,
    #[serde(skip)]
    pub usb_capacity: Option<u8>,
}

/// 同一物理 USB/HID 设备（聚合其所有集合通道）
#[derive(Debug, Clone)]
pub struct LogicalHidDevice {
    pub id: String,
    pub vendor_id: u16,
    pub product_id: u16,
    pub product_name: String,
    pub manufacturer: String,
    pub serial_number: String,
    pub channels: Vec<HidChannel>,
}

/// 驱动层单次电量读数
#[derive(Debug, Clone, Default)]
pub struct DriverReading {
    pub capacity: Option<u8>,
    pub charging: bool,
    pub offline: bool,
    pub voltage_mv: Option<u16>,
    pub device_name_override: Option<String>,
    pub device_type_override: Option<String>,
}

/// 对外统一输出的设备电量快照（供托盘、Flyout 与设置页使用）
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct BatteryDeviceSnapshot {
    /// 稳定设备标识（例如 logi:c547:4093、bt:C4A9B84E026E、ble:55F3E028BB5B、sys:battery、hid:1532:0098）
    pub id: String,
    /// 展示名称
    pub name: String,
    /// 传输来源：hid / bluetooth / ble / xinput / system
    pub transport: String,
    /// 设备类型图标：mouse / keyboard / headset / controller / camera / laptop / battery
    pub device_type: String,
    /// 驱动标识
    pub driver_id: String,
    /// 电量百分比（0..=100），未知时为 None
    pub capacity: Option<u8>,
    /// 是否充电中
    pub charging: bool,
    /// 是否离线/休眠
    pub offline: bool,
    /// 可选电压（毫伏）
    pub voltage_mv: Option<u16>,
    /// 厂商 VID（可选）
    pub vendor_id: Option<u16>,
    /// 产品 PID（可选）
    pub product_id: Option<u16>,
    /// 采样时间戳（Unix 毫秒）
    pub read_at_ms: u64,
}

/// 校准向导返回的原始 HID 枚举结构
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct HidInspectItem {
    pub vendor_id: u16,
    pub product_id: u16,
    pub product_name: String,
    pub manufacturer: String,
    pub channels: Vec<HidChannel>,
}

/// 按名称启发式推断设备类型图标
pub fn infer_device_type(name: &str, hint: Option<&str>) -> String {
    if let Some(h) = hint {
        if !h.is_empty() {
            return h.to_string();
        }
    }
    let lower = name.to_lowercase();
    if lower.contains("mouse")
        || lower.contains("superlight")
        || lower.contains("g pro")
        || lower.contains("viper")
        || lower.contains("deathadder")
        || lower.contains("basilisk")
        || lower.contains("mx master")
        || lower.contains("mx anywhere")
        || lower.contains("g304")
        || lower.contains("g502")
        || lower.contains("g903")
        || lower.contains("鼠标")
    {
        return "mouse".into();
    }
    if lower.contains("keyboard")
        || lower.contains("keychron")
        || lower.contains("g913")
        || lower.contains("g915")
        || lower.contains("mx keys")
        || lower.contains("mx mechanical")
        || lower.contains("akko")
        || lower.contains("键盘")
    {
        return "keyboard".into();
    }
    if lower.contains("headset")
        || lower.contains("headphone")
        || lower.contains("earbud")
        || lower.contains("airpods")
        || lower.contains("beats")
        || lower.contains("soundcore")
        || lower.contains("aerofit")
        || lower.contains("arctis")
        || lower.contains("inzone")
        || lower.contains("barracuda")
        || lower.contains("kraken")
        || lower.contains("pulse 3d")
        || lower.contains("wh-1000")
        || lower.contains("wf-1000")
        || lower.contains("耳机")
    {
        return "headset".into();
    }
    if lower.contains("controller")
        || lower.contains("gamepad")
        || lower.contains("dualsense")
        || lower.contains("dualshock")
        || lower.contains("xbox")
        || lower.contains("joy-con")
        || lower.contains("pro controller")
        || lower.contains("flydigi")
        || lower.contains("8bitdo")
        || lower.contains("手柄")
    {
        return "controller".into();
    }
    if lower.contains("camera") || lower.contains("webcam") || lower.contains("相机") {
        return "camera".into();
    }
    "battery".into()
}

/// 根据电压曲线线性插值换算电量百分比（与 BatteryHub fromVoltage 一致）
pub fn percent_from_voltage(mv: u16, curve: &[(u16, u8)]) -> u8 {
    if curve.is_empty() {
        return 0;
    }
    if mv >= curve[0].0 {
        return curve[0].1;
    }
    let last = curve[curve.len() - 1];
    if mv <= last.0 {
        return last.1;
    }
    for win in curve.windows(2) {
        let (v_hi, p_hi) = win[0];
        let (v_lo, p_lo) = win[1];
        if mv <= v_hi && mv >= v_lo && v_hi > v_lo {
            let ratio = (mv - v_lo) as f32 / (v_hi - v_lo) as f32;
            let pct = p_lo as f32 + ratio * (p_hi as f32 - p_lo as f32);
            return pct.round().clamp(0.0, 100.0) as u8;
        }
    }
    0
}

pub fn now_ms() -> u64 {
    use std::time::{SystemTime, UNIX_EPOCH};
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}
