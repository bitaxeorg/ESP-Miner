import { SystemInfo as ISystemInfo } from 'src/app/generated/models';
import { ByteSuffixPipe } from 'src/app/pipes/byte-suffix.pipe';
import { HashSuffixPipe } from 'src/app/pipes/hash-suffix.pipe';

export interface ChartScaleBounds {
  maxPower: number;
  maxTemp: number;
}

export type ChartValueFormatter = (value: number, args?: any) => string;

export interface ChartMetricConfig {
  label: string;
  min?: number;
  statsDivisor?: number;
  optional?: boolean;
  getValue: (info: ISystemInfo) => number;
  getSuggestedMax: (info: ISystemInfo, bounds: ChartScaleBounds) => number;
  format: ChartValueFormatter;
}

const unitFormatter = (suffix: string, precision: number): ChartValueFormatter =>
  (value, args) =>
    value.toLocaleString(undefined, {
      useGrouping: false,
      maximumFractionDigits: args?.tickmark ? undefined : precision
    }) + suffix;

const formatHashrate: ChartValueFormatter = (value, args) => HashSuffixPipe.transform(value, args);
const formatBytes: ChartValueFormatter = (value, args) => ByteSuffixPipe.transform(value, args);
const formatTemp = unitFormatter(' °C', 1);
const formatVoltage = unitFormatter(' V', 1);
const formatRpm = unitFormatter(' rpm', 0);
const formatMs = unitFormatter(' ms', 1);
const formatPlain = unitFormatter('', 0);

export const CHART_METRIC_CONFIG = {
  hashrate: {
    label: 'Hashrate',
    getValue: (info: ISystemInfo) => info.hashRate,
    getSuggestedMax: (info: ISystemInfo) => info.expectedHashrate,
    format: formatHashrate
  },
  hashrate_1m: {
    label: 'Hashrate 1m',
    getValue: (info: ISystemInfo) => info.hashRate_1m,
    getSuggestedMax: (info: ISystemInfo) => info.expectedHashrate,
    format: formatHashrate
  },
  hashrate_10m: {
    label: 'Hashrate 10m',
    getValue: (info: ISystemInfo) => info.hashRate_10m,
    getSuggestedMax: (info: ISystemInfo) => info.expectedHashrate,
    format: formatHashrate
  },
  hashrate_1h: {
    label: 'Hashrate 1h',
    getValue: (info: ISystemInfo) => info.hashRate_1h,
    getSuggestedMax: (info: ISystemInfo) => info.expectedHashrate,
    format: formatHashrate
  },
  errorPercentage: {
    label: 'Error %',
    getValue: (info: ISystemInfo) => info.errorPercentage,
    getSuggestedMax: () => 1,
    format: unitFormatter(' %', 2)
  },
  asicTemp: {
    label: 'ASIC Temp',
    getValue: (info: ISystemInfo) => info.temp,
    getSuggestedMax: (_info: ISystemInfo, bounds: ChartScaleBounds) => bounds.maxTemp,
    format: formatTemp
  },
  asicTemp2: {
    label: 'ASIC Temp 2',
    optional: true,
    getValue: (info: ISystemInfo) => info.temp2,
    getSuggestedMax: (_info: ISystemInfo, bounds: ChartScaleBounds) => bounds.maxTemp,
    format: formatTemp
  },
  vrTemp: {
    label: 'VR Temp',
    optional: true,
    getValue: (info: ISystemInfo) => info.vrTemp,
    getSuggestedMax: (_info: ISystemInfo, bounds: ChartScaleBounds) => bounds.maxTemp + 25,
    format: formatTemp
  },
  asicVoltage: {
    label: 'ASIC Voltage',
    statsDivisor: 1000,
    getValue: (info: ISystemInfo) => info.coreVoltageActual,
    getSuggestedMax: (info: ISystemInfo) => info.coreVoltage,
    format: formatVoltage
  },
  voltage: {
    label: 'Voltage',
    statsDivisor: 1000,
    getValue: (info: ISystemInfo) => info.voltage,
    getSuggestedMax: (info: ISystemInfo) => info.nominalVoltage + 0.5,
    format: formatVoltage
  },
  power: {
    label: 'Power',
    getValue: (info: ISystemInfo) => info.power,
    getSuggestedMax: (_info: ISystemInfo, bounds: ChartScaleBounds) => bounds.maxPower,
    format: unitFormatter(' W', 1)
  },
  current: {
    label: 'Current',
    statsDivisor: 1000,
    getValue: (info: ISystemInfo) => info.current,
    getSuggestedMax: (info: ISystemInfo, bounds: ChartScaleBounds) => bounds.maxPower / info.coreVoltage,
    format: unitFormatter(' A', 1)
  },
  fanSpeed: {
    label: 'Fan Speed',
    getValue: (info: ISystemInfo) => info.fanspeed,
    getSuggestedMax: () => 100,
    format: unitFormatter(' %', 1)
  },
  fanRpm: {
    label: 'Fan RPM',
    optional: true,
    getValue: (info: ISystemInfo) => info.fanrpm,
    getSuggestedMax: () => 7000,
    format: formatRpm
  },
  fan2Rpm: {
    label: 'Fan 2 RPM',
    optional: true,
    getValue: (info: ISystemInfo) => info.fan2rpm,
    getSuggestedMax: () => 7000,
    format: formatRpm
  },
  wifiRssi: {
    label: 'Wi-Fi RSSI',
    getValue: (info: ISystemInfo) => info.wifiRSSI,
    getSuggestedMax: () => 0,
    format: unitFormatter(' dBm', 0)
  },
  freeHeap: {
    label: 'Free Heap',
    getValue: (info: ISystemInfo) => info.freeHeap,
    getSuggestedMax: () => 0,
    format: formatBytes
  },
  responseTimeMin: {
    label: 'Response Time Min',
    min: 0,
    getValue: (info: ISystemInfo) => info.responseTimeMin ?? info.responseTime,
    getSuggestedMax: () => 50,
    format: formatMs
  },
  responseTimeMax: {
    label: 'Response Time Max',
    min: 0,
    getValue: (info: ISystemInfo) => info.responseTimeMax ?? info.responseTime,
    getSuggestedMax: () => 50,
    format: formatMs
  },
  none: {
    label: 'None',
    getValue: () => 0.0,
    getSuggestedMax: () => 0,
    format: formatPlain
  }
} satisfies Record<string, ChartMetricConfig>;

export type ChartMetric = keyof typeof CHART_METRIC_CONFIG;

const CHART_LABEL_TO_METRIC: Record<string, ChartMetric> = Object.fromEntries(
  (Object.entries(CHART_METRIC_CONFIG) as [ChartMetric, ChartMetricConfig][])
    .map(([key, cfg]) => [cfg.label, key])
);

export interface ChartUnitGroup {
  name: string;
  value: string;
  labels: ChartMetric[];
  type?: 'line' | 'scatter';
}

export const ChartUnitGroups: ChartUnitGroup[] = [
  { name: 'Hashrate (H/s)', value: 'hashrate', labels: ['hashrate', 'hashrate_1m', 'hashrate_10m', 'hashrate_1h'] },
  { name: 'Temperature (°C)', value: 'temperature', labels: ['asicTemp', 'asicTemp2', 'vrTemp'] },
  { name: 'Voltage (V)', value: 'voltage', labels: ['asicVoltage', 'voltage'] },
  { name: 'Power (W)', value: 'power', labels: ['power'] },
  { name: 'Current (A)', value: 'current', labels: ['current'] },
  { name: 'Fan Speed (RPM)', value: 'rpm', labels: ['fanRpm', 'fan2Rpm'] },
  { name: 'Percentage (%)', value: 'percentage', labels: ['fanSpeed', 'errorPercentage'] },
  { name: 'Wi-Fi RSSI (dBm)', value: 'rssi', labels: ['wifiRssi'] },
  { name: 'Free Heap (Bytes)', value: 'heap', labels: ['freeHeap'] },
  { name: 'Response Time (ms)', value: 'time', labels: ['responseTimeMin', 'responseTimeMax'], type: 'scatter' },
  { name: 'None', value: 'none', labels: ['none'] }
];

export function resolveChartMetric(label: string | undefined): ChartMetric | undefined {
  if (!label) return undefined;
  const metric = CHART_LABEL_TO_METRIC[label] || (label as ChartMetric);
  return metric in CHART_METRIC_CONFIG ? metric : undefined;
}

export function getChartMetricLabel(metric: string): string {
  const resolved = resolveChartMetric(metric);
  return resolved ? CHART_METRIC_CONFIG[resolved].label : metric;
}

export function getChartMetricDivisor(label: string | undefined): number | undefined {
  const metric = resolveChartMetric(label);
  return metric ? (CHART_METRIC_CONFIG[metric] as ChartMetricConfig).statsDivisor : undefined;
}

export function getChartMetricMin(label: string | undefined): number | undefined {
  const metric = resolveChartMetric(label);
  return metric ? (CHART_METRIC_CONFIG[metric] as ChartMetricConfig).min : undefined;
}

export function getChartMetricSuggestedMax(
  label: string | undefined,
  info: ISystemInfo,
  bounds: ChartScaleBounds
): number {
  const metric = resolveChartMetric(label);
  return metric ? CHART_METRIC_CONFIG[metric].getSuggestedMax(info, bounds) : 0;
}

export function getChartMetricValue(label: string | undefined, info: ISystemInfo): number {
  const metric = resolveChartMetric(label);
  return metric ? CHART_METRIC_CONFIG[metric].getValue(info) : 0.0;
}

export function formatChartMetricValue(value: number, datasetLabel: string, args?: any): string {
  if (value === undefined || value === null) return '';
  const metric = resolveChartMetric(datasetLabel);
  const formatter = metric ? CHART_METRIC_CONFIG[metric].format : formatPlain;
  return formatter(value, args);
}
