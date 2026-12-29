export interface BatteryDeviceItem {
  id: string;
  name: string;
  transport: string;
  deviceType: string;
  driverId: string;
  capacity: number | null;
  estimated?: boolean;
  charging: boolean;
  offline: boolean;
  voltageMv: number | null;
  vendorId: number | null;
  productId: number | null;
  readAtMs: number;
}

export function hasBatteryReading(device: BatteryDeviceItem): device is BatteryDeviceItem & { capacity: number } {
  // Older snapshots from the HS6209 driver contain a stale level and a fixed charging flag.
  return device.driverId !== 'onmicro-b5'
    && typeof device.capacity === 'number'
    && device.capacity >= 0 && device.capacity <= 100;
}
