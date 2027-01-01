import { SystemInfo as ISystemInfo } from 'src/app/generated/models';
import {
  formatChartMetricValue,
  getChartMetricDivisor,
  getChartMetricLabel,
  getChartMetricMin,
  getChartMetricSuggestedMax,
  getChartMetricValue
} from './chart-metrics';

const partialInfo = {
  expectedHashrate: 500,
  hashRate: 480,
  temp: 55,
  vrTemp: 62,
  coreVoltage: 1.2,
  nominalVoltage: 5.0,
  power: 15,
  responseTime: 45,
  responseTimeMin: 30,
  responseTimeMax: 60
} as ISystemInfo;

describe('chart-metrics', () => {
  it('returns 0 for response time min/max and undefined for others in getChartMetricMin', () => {
    expect(getChartMetricMin('responseTimeMin')).toBe(0);
    expect(getChartMetricMin('responseTimeMax')).toBe(0);
    expect(getChartMetricMin('hashrate')).toBeUndefined();
    expect(getChartMetricMin('none')).toBeUndefined();
    expect(getChartMetricMin(undefined)).toBeUndefined();
  });

  it('resolves labels and divisors', () => {
    expect(getChartMetricLabel('asicTemp')).toBe('ASIC Temp');
    expect(getChartMetricLabel('unknownKey')).toBe('unknownKey');
    expect(getChartMetricDivisor('asicVoltage')).toBe(1000);
    expect(getChartMetricDivisor('voltage')).toBe(1000);
    expect(getChartMetricDivisor('current')).toBe(1000);
    expect(getChartMetricDivisor('power')).toBeUndefined();
  });

  it('resolves values, suggested maxes, and formatted strings by key or display label', () => {
    expect(getChartMetricValue('ASIC Temp', partialInfo)).toBe(55);
    expect(getChartMetricValue('hashrate', partialInfo)).toBe(480);
    expect(getChartMetricSuggestedMax('vrTemp', partialInfo, { maxPower: 20, maxTemp: 75 })).toBe(100);
    expect(formatChartMetricValue(55.12, 'ASIC Temp')).toContain('°C');
    expect(formatChartMetricValue(55.12, 'unknown')).toBe('55');
  });
});
