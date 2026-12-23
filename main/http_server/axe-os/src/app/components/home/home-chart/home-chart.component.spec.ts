import { ComponentFixture, TestBed } from '@angular/core/testing';
import { provideHttpClient } from '@angular/common/http';
import { NoopAnimationsModule } from '@angular/platform-browser/animations';
import { BehaviorSubject, of, throwError } from 'rxjs';
import { HomeChartComponent } from './home-chart.component';
import { SystemApiService } from 'src/app/services/system.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { ThemeService } from 'src/app/services/theme.service';
import { LocalStorageService } from 'src/app/local-storage.service';
import { SystemInfo as ISystemInfo, SystemStatistics as ISystemStatistics } from 'src/app/generated/models';

const mockSystemInfo: ISystemInfo = {
  otaButtonRequired: 1,
  otaUnlockRemaining: 0,
  ASICModel: 'BM1370',
  apEnabled: 0,
  autofanspeed: 1,
  blockSignals: [],
  coinbaseValueUserSatoshis: 0,
  coinbasePayoutStatus: 'unknown',
  display: 'SSD1306',
  displayTimeout: 0,
  errorPercentage: 0,
  expectedHashrate: 500,
  frequency: 600,
  hostname: 'bitaxe',
  invertscreen: 0,
  isPSRAMAvailable: 1,
  manualFanSpeed: 80,
  minFanSpeed: 20,
  miningPaused: false,
  overclockEnabled: 0,
  overheat_mode: 0,
  isFirmwareUpdate: 0,
  firmwareUpdatePercent: 0,
  firmwareUpdateStatus: '',
  partitions: [],
  pools: [],
  primaryPoolIndex: 0,
  resetReason: 'Power on',
  rotation: 0,
  runningPartition: 'ota_0',
  secondaryPoolIndex: 1,
  sharesRejectedReasons: [],
  smallCoreCount: 1,
  statsFrequency: 5,
  statsLimit: 720,
  stratumCert: '',
  stratumDecodeCoinbase: true,
  stratumShareWarning: true,
  stratumExtranonceSubscribe: false,
  stratumSuggestedDifficulty: 1000,
  stratumTLS: false,
  stratumV2AuthorityPubkey: '',
  fallbackStratumCert: '',
  fallbackStratumDecodeCoinbase: true,
  fallbackStratumShareWarning: true,
  fallbackStratumExtranonceSubscribe: false,
  fallbackStratumSuggestedDifficulty: 1000,
  fallbackStratumTLS: false,
  temptarget: 60,
  useCustomWWW: 0,
  useNTP: false,
  power_fault: '',
  blockFound: 0,
  sharesAccepted: 100,
  sharesRejected: 0,
  bestDiff: 1200000000,
  bestSessionDiff: 500000000,
  uptimeSeconds: 3600,
  hashRate: 500,
  hashRate_1m: 500,
  hashRate_10m: 500,
  hashRate_1h: 500,
  temp: 55,
  temp2: 0,
  vrTemp: 0,
  fanspeed: 80,
  fanrpm: 3000,
  fan2rpm: 0,
  power: 15,
  voltage: 5000,
  nominalVoltage: 5.0,
  actualFrequency: 600,
  coreVoltageActual: 1200,
  current: 3000,
  coreVoltage: 1200,
  maxPower: 20,
  poolConnectionInfo: 'Connected',
  primaryPoolError: '',
  poolBanner: '',
  responseTime: 45,
  responseTimeMin: 45,
  responseTimeMax: 45,
  responseShareBatch: 1,
  poolDifficulty: 1000,
  asicDifficulty: 256,
  blockHeight: 800000,
  networkDifficulty: 5000000,
  scriptsig: 'test-scriptsig',
  coinbaseOutputs: [],
  coinbaseOthersCount: 0,
  coinbaseOthersValueSatoshis: 0,
  coinbaseValueTotalSatoshis: 625000000,
  hashrateMonitor: { asics: [{ errorCount: 0, domains: [500], total: 500 }] },
  showNewBlock: false,
  version: 'v2.1.2',
  boardVersion: 'v2.2',
  ssid: 'test-ssid',
  wifiStatus: 'Connected',
  wifiRSSI: -45,
  ipv4: '192.168.1.100',
  ipv6: 'fe80::1',
  macAddr: '00:11:22:33:44:55',
  cpuUsage: 12.5,
  freeHeap: 100000,
  freeHeapInternal: 50000,
  freeHeapSpiram: 50000,
  minFreeHeap: 40000,
  maxAllocHeap: 30000,
  axeOSVersion: 'v1.0.0',
  idfVersion: 'v5.1.0',
  stratumURL: 'stratum.pool.com',
  stratumUser: 'worker.name',
  stratumPort: 3333,
  stratumProtocol: 'SV1',
  fallbackStratumURL: 'fallback.pool.com',
  fallbackStratumUser: 'worker.fallback',
  fallbackStratumPort: 3333,
  fallbackStratumProtocol: 'SV1',
  isUsingFallbackStratum: 0,
  useFallbackStratum: 0,
  authEnabled: 0,
  authReadRequired: 0
};

const mockSystemStatistics: ISystemStatistics = {
  labels: ['timestamp', 'hashrate', 'power'],
  statistics: [
    [Date.now() - 60000, 500, 15],
    [Date.now(), 500, 15]
  ],
  currentTimestamp: Date.now()
};

const mockLiveDataService = {
  info$: new BehaviorSubject<ISystemInfo>(mockSystemInfo),
  connected$: of(true),
  domainHistory: []
};

const mockSystemApiService = {
  getStatistics: () => of(mockSystemStatistics)
};

const mockLocalStorageService = {
  getItem: () => null,
  setItem: () => {},
  getBool: () => false,
  setBool: () => {},
  getObject: () => null,
  setObject: () => {},
  getNumber: () => null,
  setNumber: () => {},
  removeItem: () => {}
};

describe('HomeChartComponent', () => {
  let component: HomeChartComponent;
  let fixture: ComponentFixture<HomeChartComponent>;

  beforeEach(() => {
    mockLiveDataService.info$ = new BehaviorSubject<ISystemInfo>(structuredClone(mockSystemInfo));
    TestBed.configureTestingModule({
      imports: [NoopAnimationsModule, HomeChartComponent],
      providers: [
        provideHttpClient(),
        { provide: SystemApiService, useValue: mockSystemApiService },
        { provide: LiveDataService, useValue: mockLiveDataService },
        ThemeService,
        { provide: LocalStorageService, useValue: mockLocalStorageService }
      ]
    });
    fixture = TestBed.createComponent(HomeChartComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  it('should call loadPreviousData and not prematurely updateChart when awayTime exceeds threshold', () => {
    spyOnProperty(document, 'visibilityState', 'get').and.returnValue('visible');
    const loadSpy = spyOn<any>(component, 'loadPreviousData');
    const updateChartSpy = spyOn<any>(component, 'updateChart');

    component.dataLabel = [Date.now() - 30000];
    component['lastHiddenTime'] = Date.now() - 30000;
    component['lastStatsFrequency'] = 10;

    component.onVisibilityChange();

    expect(loadSpy).toHaveBeenCalledWith(false);
    expect(updateChartSpy).not.toHaveBeenCalled();
    expect(component['lastHiddenTime']).toBe(0);
  });

  it('should call updateChart immediately when awayTime is below threshold', () => {
    spyOnProperty(document, 'visibilityState', 'get').and.returnValue('visible');
    const loadSpy = spyOn<any>(component, 'loadPreviousData');
    const updateChartSpy = spyOn<any>(component, 'updateChart');

    component.dataLabel = [Date.now() - 1000];
    component['lastHiddenTime'] = Date.now() - 2000;
    component['lastStatsFrequency'] = 10;

    component.onVisibilityChange();

    expect(loadSpy).not.toHaveBeenCalled();
    expect(updateChartSpy).toHaveBeenCalledWith(undefined, true);
    expect(component['lastHiddenTime']).toBe(0);
  });

  it('should not update chartData reference when hidden in limitDataPoints', () => {
    spyOnProperty(document, 'visibilityState', 'get').and.returnValue('hidden');
    component['statsLimit'] = 2;
    component.dataLabel = [1000, 2000, 3000];
    component.chartDatasets = {};
    const originalChartData = { labels: [], datasets: [] };
    component.chartData = originalChartData;

    component.limitDataPoints(30);

    expect(component.chartData).toBe(originalChartData);
    expect(component.dataLabel.length).toBe(2);
  });

  it('should update chartData reference when visible in limitDataPoints', () => {
    spyOnProperty(document, 'visibilityState', 'get').and.returnValue('visible');
    component['statsLimit'] = 2;
    component.dataLabel = [1000, 2000, 3000];
    component.chartDatasets = {};
    const originalChartData = { labels: [], datasets: [] };
    component.chartData = originalChartData;

    component.limitDataPoints(30);

    expect(component.chartData).not.toBe(originalChartData);
    expect(component.dataLabel.length).toBe(2);
  });

  it('should merge response time into closest neighbor when removed point has data in limitDataPoints', () => {
    component['statsLimit'] = 3;
    component.dataLabel = [1000, 2000, 2050, 4000];
    component.chartDatasets = {
      responseTimeMin: [null, 35.5, null, null],
      responseTimeMax: [null, 55.5, null, null]
    };

    component.limitDataPoints(0);

    expect(component.dataLabel.length).toBe(3);
    expect(component.dataLabel).not.toContain(2000);
    expect(component.dataLabel).toContain(2050);
    const idx2050 = component.dataLabel.indexOf(2050);
    expect(component.chartDatasets['responseTimeMin'][idx2050]).toBe(35.5);
    expect(component.chartDatasets['responseTimeMax'][idx2050]).toBe(55.5);
  });

  it('should merge min and max of either points when thinning in limitDataPoints', () => {
    component['statsLimit'] = 3;
    component.dataLabel = [1000, 2000, 2050, 4000];
    component.chartDatasets = {
      responseTimeMin: [null, 35.5, 25.0, null],
      responseTimeMax: [null, 45.5, 60.0, null]
    };

    component.limitDataPoints(0);

    expect(component.dataLabel.length).toBe(3);
    expect(component.dataLabel).toContain(2050);
    expect(component.dataLabel).not.toContain(2000);
    const idx2050 = component.dataLabel.indexOf(2050);
    expect(component.chartDatasets['responseTimeMin'][idx2050]).toBe(25.0);
    expect(component.chartDatasets['responseTimeMax'][idx2050]).toBe(60.0);
  });

  it('should clear stale timestamps when a clear=true reload fails', () => {
    component.dataLabel = [1000, 2000];
    component.chartDatasets = { hashrate: [500, 510] };
    spyOn(mockSystemApiService, 'getStatistics').and.returnValue(throwError(() => new Error('network')));

    component.form.patchValue({ chartY1Unit: 'power' });

    expect(component.dataLabel.length).toBe(0);
    expect(component.chartDatasets['power']).toEqual([]);
  });

  it('should preserve existing history when a clear=false visibility reload fails', () => {
    component.dataLabel = [1000, 2000];
    component.chartDatasets = { hashrate: [500, 510] };
    spyOn(mockSystemApiService, 'getStatistics').and.returnValue(throwError(() => new Error('network')));

    component['loadPreviousData'](false);

    expect(component.dataLabel).toEqual([1000, 2000]);
    expect(component.chartDatasets['hashrate']).toEqual([500, 510]);
  });

  it('should retain a new share received during the 1s chart throttle until the next plotted sample', () => {
    component.form.patchValue({ chartY1Unit: 'time', chartY2Unit: 'none' }, { emitEvent: false });
    component.clearDataPoints();
    component['isStatsLoaded'] = true;

    let now = 10_000;
    spyOn(Date, 'now').and.callFake(() => now);
    component['lastChartUpdate'] = 0;

    // First plotted sample establishes baseline (100 shares)
    mockLiveDataService.info$.next({ ...mockSystemInfo, sharesAccepted: 100, responseTimeMin: 40, responseTimeMax: 50 });
    expect(component.chartDatasets['responseTimeMin'].length).toBe(1);

    // Share arrives 500ms later (throttled, not plotted yet)
    now = 10_500;
    mockLiveDataService.info$.next({ ...mockSystemInfo, sharesAccepted: 101, responseTimeMin: 35, responseTimeMax: 55 });
    expect(component.chartDatasets['responseTimeMin'].length).toBe(1);

    // Next sample after >= 1000ms still sees the share increase and plots response time
    now = 11_100;
    mockLiveDataService.info$.next({ ...mockSystemInfo, sharesAccepted: 101, responseTimeMin: 35, responseTimeMax: 55 });
    expect(component.chartDatasets['responseTimeMin']).toEqual([null, 35]);
    expect(component.chartDatasets['responseTimeMax']).toEqual([null, 55]);
  });
});
