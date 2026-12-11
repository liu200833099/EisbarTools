//! 独立命令行自测工具：直接探测当前机器所有无线外设与系统电量

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.iter().any(|a| a == "--inspect") {
        let items = battery_core::inspect_hid_devices();
        println!("{}", serde_json::to_string_pretty(&items).unwrap());
        return;
    }
    let devices = battery_core::scan_all_devices(true, true);
    println!("{}", serde_json::to_string_pretty(&devices).unwrap());
}
