// Web Serial API 最小型別聲明（Chrome/Edge 專屬；TS lib.dom 未收錄）。
// 只聲明本專案用到嘅面：requestPort／getPorts／open／close／readable／writable。

interface SerialPortInfo {
  usbVendorId?: number;
  usbProductId?: number;
}

interface SerialOptions {
  baudRate: number;
  dataBits?: 7 | 8;
  stopBits?: 1 | 2;
  parity?: "none" | "even" | "odd";
  bufferSize?: number;
  flowControl?: "none" | "hardware";
}

interface SerialSignals {
  dataCarrierDetect?: boolean;
  clearToSend?: boolean;
  ringIndicator?: boolean;
  dataSetReady?: boolean;
  dataTerminalReady?: boolean;
}

interface SerialPort extends EventTarget {
  readonly readable: ReadableStream<Uint8Array> | null;
  readonly writable: WritableStream<Uint8Array> | null;
  open(options: SerialOptions): Promise<void>;
  close(): Promise<void>;
  forget(): Promise<void>;
  getInfo(): SerialPortInfo;
  getSignals(): Promise<SerialSignals>;
  setSignals(signals: SerialSignals): Promise<void>;
}

interface SerialPortRequestOptions {
  filters?: SerialPortInfo[];
}

interface Serial extends EventTarget {
  getPorts(): Promise<SerialPort[]>;
  requestPort(options?: SerialPortRequestOptions): Promise<SerialPort>;
}

interface Navigator {
  readonly serial: Serial;
}
