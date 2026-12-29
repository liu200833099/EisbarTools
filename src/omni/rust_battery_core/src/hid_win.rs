//! 纯 Windows 原生 HID 传输层（SetupAPI + hid.dll + 异步 OVERLAPPED 超时读写）
//! 零第三方 C 库依赖，规避阻塞死锁并支持共享打开（与官方驱动如 G HUB 共存）。

use crate::system_power::{device_battery, prop_to_string, read_devnode_prop};
use crate::types::{HidChannel, LogicalHidDevice};
use std::collections::BTreeMap;
use std::ffi::c_void;
use std::os::windows::ffi::OsStrExt;
use std::time::{Duration, Instant};
use windows::core::{GUID, PCWSTR};
use windows::Win32::Devices::DeviceAndDriverInstallation::{
    CM_Get_Device_IDW, CM_Get_Parent, SetupDiDestroyDeviceInfoList, SetupDiEnumDeviceInterfaces,
    SetupDiGetClassDevsW, SetupDiGetDeviceInterfaceDetailW, CR_SUCCESS, DIGCF_DEVICEINTERFACE,
    DIGCF_PRESENT, SP_DEVICE_INTERFACE_DATA, SP_DEVICE_INTERFACE_DETAIL_DATA_W, SP_DEVINFO_DATA,
};
use windows::Win32::Devices::HumanInterfaceDevice::{
    HidD_FreePreparsedData, HidD_GetAttributes, HidD_GetFeature, HidD_GetHidGuid,
    HidD_GetManufacturerString, HidD_GetPreparsedData, HidD_GetProductString,
    HidD_GetSerialNumberString, HidD_SetFeature, HidP_GetCaps, HIDD_ATTRIBUTES, HIDP_CAPS,
    HIDP_STATUS_SUCCESS, PHIDP_PREPARSED_DATA,
};
use windows::Win32::Devices::Properties::DEVPKEY_Device_BusReportedDeviceDesc;
use windows::Win32::Foundation::{
    CloseHandle, GetLastError, ERROR_IO_PENDING, HANDLE, INVALID_HANDLE_VALUE, WAIT_OBJECT_0,
};
use windows::Win32::Storage::FileSystem::{
    CreateFileW, ReadFile, WriteFile, FILE_ATTRIBUTE_NORMAL, FILE_FLAG_OVERLAPPED,
    FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_SHARE_READ, FILE_SHARE_WRITE, OPEN_EXISTING,
};
use windows::Win32::System::Threading::{CreateEventW, WaitForSingleObject};
use windows::Win32::System::IO::{CancelIoEx, GetOverlappedResult, OVERLAPPED};

fn to_wide_null(s: &str) -> Vec<u16> {
    std::ffi::OsStr::new(s)
        .encode_wide()
        .chain(std::iter::once(0))
        .collect()
}

fn wide_buf_to_string(buf: &[u16]) -> String {
    let end = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
    String::from_utf16_lossy(&buf[..end]).trim().to_string()
}

fn parse_interface_number(path: &str) -> i32 {
    let upper = path.to_uppercase();
    if let Some(idx) = upper.find("&MI_") {
        let slice = &upper[idx + 4..];
        if slice.len() >= 2 {
            if let Ok(v) = i32::from_str_radix(&slice[..2], 16) {
                return v;
            }
        }
    }
    -1
}

/// HID 集合 → USB 接口（可选）→ USB 物理设备。遇到非 USB 父节点即停止，
/// 避免把蓝牙适配器、USB 集线器或虚拟鼠标当成当前外设。
fn usb_parent(mut node: u32, ch: &mut HidChannel) {
    let mut level = device_battery(node);
    for _ in 0..2 {
        let mut parent = 0;
        let mut id = [0u16; 256];
        unsafe {
            if CM_Get_Parent(&mut parent, node, 0) != CR_SUCCESS
                || CM_Get_Device_IDW(parent, &mut id, 0) != CR_SUCCESS
            {
                return;
            }
        }
        let instance = wide_buf_to_string(&id).to_ascii_lowercase();
        if !instance.starts_with("usb\\vid_") {
            return;
        }
        level = level.or_else(|| device_battery(parent));
        if !instance.contains("&mi_") {
            ch.usb_instance = Some(instance);
            ch.usb_capacity = level;
            if ch.product_name.is_empty() {
                if let Some(raw) = read_devnode_prop(parent, &DEVPKEY_Device_BusReportedDeviceDesc)
                {
                    ch.product_name = prop_to_string(&raw);
                }
            }
            return;
        }
        node = parent;
    }
}

/// 枚举当前系统中所有在线 HID 通道
pub fn enumerate_hid_channels() -> Vec<HidChannel> {
    let mut channels = Vec::new();
    unsafe {
        let mut hid_guid: GUID = HidD_GetHidGuid();
        let dev_info = match SetupDiGetClassDevsW(
            Some(&mut hid_guid),
            PCWSTR::null(),
            None,
            DIGCF_PRESENT | DIGCF_DEVICEINTERFACE,
        ) {
            Ok(h) => h,
            Err(_) => return channels,
        };

        let mut index = 0u32;
        loop {
            let mut iface_data = SP_DEVICE_INTERFACE_DATA {
                cbSize: std::mem::size_of::<SP_DEVICE_INTERFACE_DATA>() as u32,
                ..Default::default()
            };
            if SetupDiEnumDeviceInterfaces(dev_info, None, &hid_guid, index, &mut iface_data)
                .is_err()
            {
                break;
            }
            index += 1;

            let mut required_size = 0u32;
            let _ = SetupDiGetDeviceInterfaceDetailW(
                dev_info,
                &iface_data,
                None,
                0,
                Some(&mut required_size),
                None,
            );
            if required_size == 0 || required_size > 8192 {
                continue;
            }

            let mut detail_buf = vec![0u8; required_size as usize];
            let detail_ptr = detail_buf.as_mut_ptr() as *mut SP_DEVICE_INTERFACE_DETAIL_DATA_W;
            (*detail_ptr).cbSize = std::mem::size_of::<SP_DEVICE_INTERFACE_DETAIL_DATA_W>() as u32;
            let mut device = SP_DEVINFO_DATA {
                cbSize: std::mem::size_of::<SP_DEVINFO_DATA>() as u32,
                ..Default::default()
            };

            if SetupDiGetDeviceInterfaceDetailW(
                dev_info,
                &iface_data,
                Some(detail_ptr),
                required_size,
                None,
                Some(&mut device),
            )
            .is_err()
            {
                continue;
            }

            let path_ptr = &(*detail_ptr).DevicePath as *const u16;
            let max_chars = (required_size as usize
                - std::mem::offset_of!(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath))
                / 2;
            let path_slice = std::slice::from_raw_parts(path_ptr, max_chars);
            let path = wide_buf_to_string(path_slice);
            if path.is_empty() {
                continue;
            }

            // 以 0 权限打开仅用于查询属性与描述符，系统键盘/鼠标也能无权限障碍读取
            let wide_path = to_wide_null(&path);
            let handle = match CreateFileW(
                PCWSTR(wide_path.as_ptr()),
                0,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                None,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                None,
            ) {
                Ok(h) if h != INVALID_HANDLE_VALUE => h,
                _ => continue,
            };

            let mut attrs = HIDD_ATTRIBUTES {
                Size: std::mem::size_of::<HIDD_ATTRIBUTES>() as u32,
                ..Default::default()
            };
            let ok_attr = HidD_GetAttributes(handle, &mut attrs).as_bool();

            let mut caps = HIDP_CAPS::default();
            let mut ok_caps = false;
            let mut preparsed = PHIDP_PREPARSED_DATA::default();
            if HidD_GetPreparsedData(handle, &mut preparsed).as_bool() {
                if HidP_GetCaps(preparsed, &mut caps) == HIDP_STATUS_SUCCESS {
                    ok_caps = true;
                }
                let _ = HidD_FreePreparsedData(preparsed);
            }

            let mut prod_buf = [0u16; 128];
            let product_name = if HidD_GetProductString(
                handle,
                prod_buf.as_mut_ptr() as *mut c_void,
                (prod_buf.len() * 2) as u32,
            )
            .as_bool()
            {
                wide_buf_to_string(&prod_buf)
            } else {
                String::new()
            };

            let mut mfg_buf = [0u16; 128];
            let manufacturer = if HidD_GetManufacturerString(
                handle,
                mfg_buf.as_mut_ptr() as *mut c_void,
                (mfg_buf.len() * 2) as u32,
            )
            .as_bool()
            {
                wide_buf_to_string(&mfg_buf)
            } else {
                String::new()
            };

            let mut sn_buf = [0u16; 128];
            let serial_number = if HidD_GetSerialNumberString(
                handle,
                sn_buf.as_mut_ptr() as *mut c_void,
                (sn_buf.len() * 2) as u32,
            )
            .as_bool()
            {
                wide_buf_to_string(&sn_buf)
            } else {
                String::new()
            };

            let _ = CloseHandle(handle);

            if ok_attr && ok_caps {
                let mut channel = HidChannel {
                    interface_number: parse_interface_number(&path),
                    path,
                    vendor_id: attrs.VendorID,
                    product_id: attrs.ProductID,
                    usage_page: caps.UsagePage,
                    usage: caps.Usage,
                    input_report_len: caps.InputReportByteLength,
                    output_report_len: caps.OutputReportByteLength,
                    feature_report_len: caps.FeatureReportByteLength,
                    product_name,
                    manufacturer,
                    serial_number,
                    ..Default::default()
                };
                usb_parent(device.DevInst, &mut channel);
                channels.push(channel);
            }
        }

        let _ = SetupDiDestroyDeviceInfoList(dev_info);
    }
    channels
}

/// 以 USB 物理实例合并多个接口，同时保留接在不同端口的同型号外设。
pub fn group_hid_devices(channels: Vec<HidChannel>) -> Vec<LogicalHidDevice> {
    let mut map: BTreeMap<String, LogicalHidDevice> = BTreeMap::new();
    for ch in channels {
        // 跳过纯系统虚拟/无 VID 的设备
        if ch.vendor_id == 0 {
            continue;
        }
        let key = if let Some(instance) = &ch.usb_instance {
            format!(
                "hid:{:04x}:{:04x}:{}",
                ch.vendor_id,
                ch.product_id,
                instance.rsplit('\\').next().unwrap_or(instance)
            )
        } else if ch.serial_number.len() >= 4 {
            format!(
                "hid:{:04x}:{:04x}:{}",
                ch.vendor_id, ch.product_id, ch.serial_number
            )
        } else {
            format!("hid:{:04x}:{:04x}", ch.vendor_id, ch.product_id)
        };
        let entry = map.entry(key.clone()).or_insert_with(|| LogicalHidDevice {
            id: key,
            vendor_id: ch.vendor_id,
            product_id: ch.product_id,
            product_name: ch.product_name.clone(),
            manufacturer: ch.manufacturer.clone(),
            serial_number: ch.serial_number.clone(),
            channels: Vec::new(),
        });
        if entry.product_name.is_empty() && !ch.product_name.is_empty() {
            entry.product_name = ch.product_name.clone();
        }
        if entry.manufacturer.is_empty() && !ch.manufacturer.is_empty() {
            entry.manufacturer = ch.manufacturer.clone();
        }
        entry.channels.push(ch);
    }
    map.into_values().collect()
}

/// 已打开的异步 HID 通道句柄，离开作用域自动关闭
pub struct HidHandle {
    handle: HANDLE,
    pub input_len: usize,
    pub output_len: usize,
    pub feature_len: usize,
}

impl Drop for HidHandle {
    fn drop(&mut self) {
        if self.handle != INVALID_HANDLE_VALUE && !self.handle.is_invalid() {
            unsafe {
                let _ = CloseHandle(self.handle);
            }
        }
    }
}

impl HidHandle {
    pub(crate) fn raw_handle(&self) -> HANDLE {
        self.handle
    }

    /// 以读写共享 + OVERLAPPED 打开 HID 通道；若写权限被占用则自动回退只读/Feature 模式
    pub fn open(ch: &HidChannel) -> Result<Self, String> {
        let wide = to_wide_null(&ch.path);
        let access_candidates = [
            (FILE_GENERIC_READ | FILE_GENERIC_WRITE).0,
            FILE_GENERIC_READ.0,
            0u32,
        ];
        for access in access_candidates {
            let res = unsafe {
                CreateFileW(
                    PCWSTR(wide.as_ptr()),
                    access,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    None,
                    OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED,
                    None,
                )
            };
            if let Ok(h) = res {
                if h != INVALID_HANDLE_VALUE {
                    return Ok(Self {
                        handle: h,
                        input_len: ch.input_report_len as usize,
                        output_len: ch.output_report_len as usize,
                        feature_len: ch.feature_report_len as usize,
                    });
                }
            }
        }
        Err(format!("无法打开 HID 通道 {}", ch.path))
    }

    /// 清空内核输入队列中的历史脏包（非阻塞快速排空）
    pub fn drain_input(&self) {
        for _ in 0..8 {
            match self.read_timeout(5) {
                Ok(Some(_)) => continue,
                _ => break,
            }
        }
    }

    /// 写 Output Report（按设备 output_len 自动补零对齐）
    pub fn write_report(&self, data: &[u8], timeout_ms: u32) -> Result<(), String> {
        let target_len = if self.output_len > 0 {
            self.output_len.max(data.len())
        } else {
            data.len()
        };
        let mut buf = vec![0u8; target_len];
        let copy_n = data.len().min(target_len);
        buf[..copy_n].copy_from_slice(&data[..copy_n]);

        unsafe {
            let event = CreateEventW(None, true, false, PCWSTR::null())
                .map_err(|e| format!("CreateEvent 失败: {e}"))?;
            let mut ov = OVERLAPPED {
                hEvent: event,
                ..Default::default()
            };
            let mut written = 0u32;
            let res = WriteFile(self.handle, Some(&buf), Some(&mut written), Some(&mut ov));
            if res.is_err() {
                if GetLastError() != ERROR_IO_PENDING {
                    let _ = CloseHandle(event);
                    return Err("WriteFile 失败".into());
                }
                let wait = WaitForSingleObject(event, timeout_ms);
                if wait != WAIT_OBJECT_0 {
                    let _ = CancelIoEx(self.handle, Some(&ov));
                    let _ = GetOverlappedResult(self.handle, &ov, &mut written, true);
                    let _ = CloseHandle(event);
                    return Err("WriteFile 超时".into());
                }
                if GetOverlappedResult(self.handle, &ov, &mut written, false).is_err() {
                    let _ = CloseHandle(event);
                    return Err("WriteFile 异步结果失败".into());
                }
            }
            let _ = CloseHandle(event);
            Ok(())
        }
    }

    /// 带超时读取一帧 Input Report
    pub fn read_timeout(&self, timeout_ms: u32) -> Result<Option<Vec<u8>>, String> {
        let len = if self.input_len > 0 {
            self.input_len
        } else {
            65
        };
        let mut buf = vec![0u8; len];
        unsafe {
            let event = CreateEventW(None, true, false, PCWSTR::null())
                .map_err(|e| format!("CreateEvent 失败: {e}"))?;
            let mut ov = OVERLAPPED {
                hEvent: event,
                ..Default::default()
            };
            let mut read_bytes = 0u32;
            let res = ReadFile(
                self.handle,
                Some(&mut buf),
                Some(&mut read_bytes),
                Some(&mut ov),
            );
            if res.is_err() {
                if GetLastError() != ERROR_IO_PENDING {
                    let _ = CloseHandle(event);
                    return Err("ReadFile 失败".into());
                }
                let wait = WaitForSingleObject(event, timeout_ms);
                if wait != WAIT_OBJECT_0 {
                    let _ = CancelIoEx(self.handle, Some(&ov));
                    let _ = GetOverlappedResult(self.handle, &ov, &mut read_bytes, true);
                    let _ = CloseHandle(event);
                    return Ok(None);
                }
                if GetOverlappedResult(self.handle, &ov, &mut read_bytes, false).is_err() {
                    let _ = CloseHandle(event);
                    return Ok(None);
                }
            }
            let _ = CloseHandle(event);
            buf.truncate(read_bytes as usize);
            if buf.is_empty() {
                Ok(None)
            } else {
                Ok(Some(buf))
            }
        }
    }

    /// 发送 Feature Report
    pub fn send_feature_report(&self, data: &[u8]) -> Result<(), String> {
        let target_len = if self.feature_len > 0 {
            self.feature_len.max(data.len())
        } else {
            data.len()
        };
        let mut buf = vec![0u8; target_len];
        let copy_n = data.len().min(target_len);
        buf[..copy_n].copy_from_slice(&data[..copy_n]);
        let ok = unsafe {
            HidD_SetFeature(self.handle, buf.as_ptr() as *const c_void, buf.len() as u32).as_bool()
        };
        if ok {
            Ok(())
        } else {
            Err("HidD_SetFeature 失败".into())
        }
    }

    /// 读取 Feature Report（首字节为 Report ID）
    pub fn get_feature_report(&self, report_id: u8, len: usize) -> Result<Vec<u8>, String> {
        let target_len = if self.feature_len > 0 {
            self.feature_len.max(len)
        } else {
            len
        };
        let mut buf = vec![0u8; target_len];
        if !buf.is_empty() {
            buf[0] = report_id;
        }
        let ok = unsafe {
            HidD_GetFeature(
                self.handle,
                buf.as_mut_ptr() as *mut c_void,
                buf.len() as u32,
            )
            .as_bool()
        };
        if ok {
            Ok(buf)
        } else {
            Err("HidD_GetFeature 失败".into())
        }
    }

    /// 通用一问一答交互辅助：发请求后在超时内循环收帧直至 predicate 返回 Some(T)
    pub fn exchange<T, F>(
        &self,
        request: &[u8],
        timeout_ms: u64,
        mut matcher: F,
    ) -> Result<T, String>
    where
        F: FnMut(&[u8]) -> Result<Option<T>, String>,
    {
        self.drain_input();
        self.write_report(request, 300)?;
        let deadline = Instant::now() + Duration::from_millis(timeout_ms);
        while Instant::now() < deadline {
            let left = deadline
                .saturating_duration_since(Instant::now())
                .as_millis()
                .min(80) as u32;
            if let Some(frame) = self.read_timeout(left.max(10))? {
                if let Some(val) = matcher(&frame)? {
                    return Ok(val);
                }
            }
        }
        Err("timeout waiting for reply".into())
    }
}
