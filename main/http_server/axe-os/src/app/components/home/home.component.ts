import { Component, OnInit, ViewChild, Input, OnDestroy, ElementRef, HostListener, effect, NgZone, ChangeDetectionStrategy, ChangeDetectorRef } from '@angular/core';
import { map, Observable, shareReplay, Subscription, switchMap, tap, first, Subject, takeUntil, BehaviorSubject, filter, combineLatest, finalize, catchError, of, startWith } from 'rxjs';
import { HttpErrorResponse } from '@angular/common/http';
import { getHttpErrorMessage } from 'src/app/utils/error-handler';
import { isFrequencyLow } from 'src/app/utils/common-functions';
import { FormBuilder, FormGroup, FormsModule, ReactiveFormsModule } from '@angular/forms';
import { ToastrService } from 'ngx-toastr';
import { DateAgoPipe } from 'src/app/pipes/date-ago.pipe';
import { HashSuffixPipe } from 'src/app/pipes/hash-suffix.pipe';
import { ByteSuffixPipe } from 'src/app/pipes/byte-suffix.pipe';
import { DiffSuffixPipe } from 'src/app/pipes/diff-suffix.pipe';
import { QuicklinkService } from 'src/app/services/quicklink.service';
import { ShareRejectionExplanationService } from 'src/app/services/share-rejection-explanation.service';
import { LoadingService } from 'src/app/services/loading.service';
import { SystemApiService } from 'src/app/services/system.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { ThemeService } from 'src/app/services/theme.service';
import { LayoutService } from 'src/app/layout/service/app.layout.service';
import { SystemInfo as ISystemInfo, SystemStatistics as ISystemStatistics } from 'src/app/generated/models';
import { Title } from '@angular/platform-browser';
import { AppChartComponent } from '../chart/app-chart.component';
import { SelectOption } from 'src/app/models/select-option.model';
import { CHART_LABELS, ChartMetric, ChartUnitGroups, CHART_LABEL_TO_METRIC } from 'src/models/chart-labels';
import { LocalStorageService } from 'src/app/local-storage.service';
import { GridStack, GridItemHTMLElement } from 'gridstack';
import { DashboardEditService, WidgetDef } from 'src/app/services/dashboard-edit.service';
import { AsyncPipe, DecimalPipe } from '@angular/common';
import { TooltipDirective } from '../../directives/tooltip.directive';
import { TooltipTextIconComponent } from '../tooltip-text-icon/tooltip-text-icon.component';
import { DropdownComponent } from '../dropdown/dropdown.component';
import { ProgressbarComponent } from '../progressbar/progressbar.component';
import { ConfettiComponent } from '../confetti/confetti.component';
import { AddressPipe } from '../../pipes/address.pipe';
import { SatsPipe } from '../../pipes/sats.pipe';
import { NgTemplateOutlet } from '@angular/common';

type PoolLabel = 'Primary' | 'Fallback';
type MessageType =
  | 'SYSTEM_INFO_ERROR'
  | 'MINING_PAUSED'
  | 'DEVICE_OVERHEAT'
  | 'POWER_FAULT'
  | 'FREQUENCY_LOW'
  | 'FALLBACK_STRATUM'
  | 'NOT_SOLO_MINING'
  | 'NO_MINING_REWARD'
  | 'HARDWARE_FAULT'
  | 'MINING_FAULT'
  | 'POOL_DIFFICULTY_LOW';

interface ISystemMessage {
  type: MessageType;
  severity: 'error' | 'warn' | 'info';
  text: string;
}
interface ISystemInfoError {
  duration: number;
  startTime: number | null;
}

export interface SparklineDomainCell {
  id: string;
  domainNumber: number;
  hashrate: string;
  nominalY: number;
  path: string;
  tooltip: string;
}

export interface SparklineAsicRow {
  id: string;
  label: string;
  cells: SparklineDomainCell[];
}

const HOME_CHART_DATA_SOURCES = 'HOME_CHART_DATA_SOURCES';
const HOME_CHART_HIDDEN_SENSORS = 'HOME_CHART_HIDDEN_SENSORS';
const DASHBOARD_LAYOUT_KEY = 'DASHBOARD_LAYOUT_V1';
const HIDDEN_WIDGETS_KEY = 'DASHBOARD_HIDDEN_WIDGETS';
const DEFAULT_CELL_HEIGHT = 40;
const DEFAULT_HIDDEN_SENSORS = new Set(['hashrate_1m', 'hashrate_10m', 'hashrate_1h', 'vrTemp', 'none']);

const WIDGET_DEFAULTS: WidgetDef[] = [
  { id: 'hashrate',    label: 'Hashrate',            x: 0, y: 0,   w: 3,  h: 5,  minW: 2, minH: 3 },
  { id: 'efficiency',  label: 'Efficiency',          x: 3, y: 0,   w: 3,  h: 5,  minW: 2, minH: 3 },
  { id: 'shares',      label: 'Shares',              x: 6, y: 0,   w: 3,  h: 5,  minW: 2, minH: 3 },
  { id: 'bestdiff',    label: 'Best Difficulty',     x: 9, y: 0,   w: 3,  h: 5,  minW: 2, minH: 3 },
  { id: 'chart',       label: 'Chart',               x: 0, y: 5,   w: 12, h: 0,  minW: 4, minH: 8 },
  { id: 'power',       label: 'Power',               x: 0, y: 5,   w: 4,  h: 7,  minW: 2, minH: 3 },
  { id: 'heat',        label: 'Heat',                x: 4, y: 5,   w: 4,  h: 7,  minW: 2, minH: 3 },
  { id: 'fan',         label: 'Fan',                 x: 8, y: 5,   w: 4,  h: 7,  minW: 2, minH: 3 },
  { id: 'pool',        label: 'Pool',                x: 0, y: 12,  w: 4,  h: 6,  minW: 2, minH: 3 },
  { id: 'blockheader', label: 'Block Header',        x: 4, y: 12,  w: 4,  h: 6,  minW: 2, minH: 3 },
  { id: 'registers',   label: 'Hashrate Registers',  x: 8, y: 12,  w: 4,  h: 6,  minW: 2, minH: 3 },
  { id: 'misc',        label: 'Misc',                x: 0, y: 18,  w: 4,  h: 6,  minW: 2, minH: 3 },
];

@Component({
  selector: 'app-home',
  templateUrl: './home.component.html',
  styleUrls: ['./home.component.scss'],
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [
    TooltipDirective,
    TooltipTextIconComponent,
    NgTemplateOutlet,
    FormsModule,
    ReactiveFormsModule,
    DropdownComponent,
    AppChartComponent,
    ProgressbarComponent,
    ConfettiComponent,
    AsyncPipe,
    DecimalPipe,
    DateAgoPipe,
    HashSuffixPipe,
    DiffSuffixPipe,
    AddressPipe,
    SatsPipe
  ]
})
export class HomeComponent implements OnInit, OnDestroy {
  public messages: ISystemMessage[] = [];

  public info$!: Observable<ISystemInfo>;
  public stats$!: Observable<ISystemStatistics>;
  public pools$!: Observable<SelectOption<PoolLabel>[]>;

  public chartOptions: any;
  public dataLabel: number[] = [];
  public hashrateData: number[] = [];
  public powerData: number[] = [];
  public chartDatasets: { [key: string]: (number | null)[] } = {};
  public chartUnitGroups = ChartUnitGroups;
  public chartHiddenSensors: Record<string, boolean> = {};
  public chartData?: any;

  public maxPower: number = 0;
  public nominalVoltage: number = 0;
  public maxTemp: number = 75;
  public maxRpm: number = 7000;
  public maxFrequency: number = 800;

  public quickLink$!: Observable<string | undefined>;

  public activePoolURL!: string;
  public activePoolPort!: number;
  public activePoolUser!: string;
  public activePoolLabel!: PoolLabel;
  public activePoolProtocol!: string;
  public activePoolTLS: boolean = false;
  public responseTime!: number;
  private isChangingPool: boolean = false;
  private targetPoolLabel: PoolLabel | null = null;

  public flashShareAccepted: boolean = false;
  public flashShareRejected: boolean = false;
  public flashWorkReceived: boolean = false;
  private shareAcceptedTimeout: any;
  private shareRejectedTimeout: any;
  private workReceivedTimeout: any;
  private lastSharesAcceptedCount: number = -1;
  private lastSharesRejectedCount: number = -1;
  private lastWorkReceived: number = -1;

  public systemInfoError$ = new BehaviorSubject<ISystemInfoError>({
    duration: 0,
    startTime: null
  });

  public hashrateAverages: { label: string, key: 'hashRate_1m' | 'hashRate_10m' | 'hashRate_1h' }[] = [
    { label: '1m', key: 'hashRate_1m' },
    { label: '10m', key: 'hashRate_10m' },
    { label: '1h', key: 'hashRate_1h' }
  ];

  @ViewChild('chart')
  private chart?: AppChartComponent

  private gridStackEl?: ElementRef<HTMLElement>;
  @ViewChild('gridStack', { static: false })
  set gridStackRef(el: ElementRef<HTMLElement>) {
    if (el && !this.grid) {
      this.gridStackEl = el;
      this.initGridStack();
    }
  }
  private grid!: GridStack;
  public editMode = false;
  public widgetDefs = WIDGET_DEFAULTS;
  public hiddenWidgets = new Set<string>();
  private stashedWidgets = new Map<string, HTMLElement>();

  private currentInterval: any = HomeComponent.ADAPTIVE_TICK_INTERVALS[0];
  private chartWidth: number = 800;

  private static readonly ADAPTIVE_TICK_INTERVALS = [
    { unit: 'second', step: 1, ms: 1000 },
    { unit: 'second', step: 2, ms: 2000 },
    { unit: 'second', step: 5, ms: 5000 },
    { unit: 'second', step: 10, ms: 10000 },
    { unit: 'second', step: 15, ms: 15000 },
    { unit: 'second', step: 30, ms: 30000 },
    { unit: 'minute', step: 1, ms: 60000 },
    { unit: 'minute', step: 2, ms: 120000 },
    { unit: 'minute', step: 5, ms: 300000 },
    { unit: 'minute', step: 10, ms: 600000 },
    { unit: 'minute', step: 15, ms: 900000 },
    { unit: 'minute', step: 30, ms: 1800000 },
    { unit: 'hour', step: 1, ms: 3600000 },
    { unit: 'hour', step: 2, ms: 7200000 },
    { unit: 'hour', step: 4, ms: 14400000 },
    { unit: 'hour', step: 6, ms: 21600000 },
    { unit: 'hour', step: 12, ms: 43200000 },
    { unit: 'day', step: 1, ms: 86400000 },
    { unit: 'day', step: 2, ms: 172800000 } // Max data retention is 1 month
  ];

  private pageDefaultTitle: string = '';
  private lastChartUpdate: number = 0;
  private lastBucket: number = -1;

  // Performance optimization cache properties
  private primaryColorRgb: { r: number, g: number, b: number } = { r: 0, g: 0, b: 0 };
  public sparklineAsicRows: SparklineAsicRow[] = [];
  public sparklineViewBox: string = '0 0 100 30';
  private isHardwareConfigInitialized = false;
  public asicsAmount: number = 0;
  public asicDomainsAmount: number = 0;
  public domainUnit: string = 'GH/s';
  public domainPower: number = 3;
  public efficiency: number = 0;
  public efficiencyAverage: number = 0;
  public expectedEfficiency: number = 0;
  public activePoolShareWarning: boolean = true;
  public orderedCoinbaseOutputs: ISystemInfo['coinbaseOutputs'] = [];
  public sortedRejectionReasons: Array<{ message: string; count: number; percentage: number }> = [];
  public networkDifficultyPercentage: string = '0';
  public payoutPercentage: number = -1;
  public chartDataSources: { name: string; value: string }[] = [];
  private lastHasVrTemp = false;
  private lastHasAsicTemp2 = false;
  private lastHasFanRpm = false;
  private lastHasFan2Rpm = false;

  private destroy$ = new Subject<void>();
  private statsSubscription?: Subscription;
  private latestInfo?: ISystemInfo;
  private liveDataStarted = false;
  private resizeTimer: any;
  public form!: FormGroup;

  private staleCheckInterval: any;
  private lastMessageTime: number = 0;
  private isStatsLoaded: boolean = false;
  private lastStatsFrequency: number = 30;
  private lastHiddenTime: number = 0;
  private statsLimit: number = 720;

  @Input() uri = '';

  constructor(
    private fb: FormBuilder,
    private systemService: SystemApiService,
    private themeService: ThemeService,
    private quickLinkService: QuicklinkService,
    private titleService: Title,
    private loadingService: LoadingService,
    private toastr: ToastrService,
    private liveDataService: LiveDataService,
    private shareRejectReasonsService: ShareRejectionExplanationService,
    private storageService: LocalStorageService,
    private dashboardEditService: DashboardEditService,
    public layoutService: LayoutService,
    private ngZone: NgZone,
    private cd: ChangeDetectorRef
  ) {
    this.initializeChart();

    effect(() => {
      // Refresh grid when wide view toggles
      if (this.layoutService.isWideView() !== undefined) {
        setTimeout(() => {
          this.grid?.compact();
          this.chart?.chart?.resize();
        }, 100);
      }
    });
  }

  ngOnInit(): void {
    this.dashboardEditService.widgetDefs = this.widgetDefs;
    this.dashboardEditService.isActive$.next(true);

    this.dashboardEditService.editMode$
      .pipe(takeUntil(this.destroy$))
      .subscribe(mode => {
        this.editMode = mode;
        if (this.grid) {
          this.grid.enableMove(mode);
          this.grid.enableResize(mode);
        }
      });

    this.dashboardEditService.resetRequested$
      .pipe(takeUntil(this.destroy$))
      .subscribe(() => this.resetLayout());

    this.dashboardEditService.toggleWidgetRequested$
      .pipe(takeUntil(this.destroy$))
      .subscribe(id => this.toggleWidgetVisibility(id));

    this.themeService.getThemeSettings()
      .pipe(takeUntil(this.destroy$))
      .subscribe(() => {
        this.updateChartColors();
      });

    this.pageDefaultTitle = this.titleService.getTitle();
    this.loadingService.loading$.next(true);

    let dataSources = this.storageService.getItem(HOME_CHART_DATA_SOURCES);
    let parsedConfig: any = { chartY1Unit: 'hashrate', chartY2Unit: 'temperature' };
    
    if (dataSources !== null) {
      try {
        const stored = JSON.parse(dataSources);
        // Migration from old strings
        if (stored.chartY1Data) parsedConfig.chartY1Unit = 'hashrate';
        if (stored.chartY2Data) parsedConfig.chartY2Unit = 'temperature';
        if (stored.chartY1Unit) parsedConfig.chartY1Unit = stored.chartY1Unit;
        if (stored.chartY2Unit) parsedConfig.chartY2Unit = stored.chartY2Unit;
      } catch (e) { }
    }

    let hiddenSensors = this.storageService.getItem(HOME_CHART_HIDDEN_SENSORS);
    if (hiddenSensors !== null) {
      try {
        this.chartHiddenSensors = JSON.parse(hiddenSensors);
      } catch (e) { }
    }

    this.form = this.fb.group(parsedConfig);

    this.form.valueChanges.pipe(
      takeUntil(this.destroy$)
    ).subscribe(() => {
      this.storageService.setItem(HOME_CHART_DATA_SOURCES, JSON.stringify(this.form.getRawValue()));
      this.loadPreviousData();
    });

    this.ngZone.runOutsideAngular(() => {
      this.staleCheckInterval = setInterval(() => this.checkStaleData(), 1000);
    });

    this.loadPreviousData();
  }

  @HostListener('document:visibilitychange')
  @HostListener('window:focus')
  public onVisibilityChange() {
    if (document.visibilityState === 'hidden') {
      if (!this.lastHiddenTime) {
        this.lastHiddenTime = Date.now();
      }
      return;
    }

    if (document.visibilityState === 'visible') {
      // Reset lastMessageTime to prevent stale data warning immediately after wake up
      if (this.lastMessageTime > 0) {
        this.lastMessageTime = Date.now();
      }
      // Also clear any existing stale connection error
      const systemInfoError = this.systemInfoError$.value;
      if (!!systemInfoError.duration) {
        this.systemInfoError$.next({ duration: 0, startTime: null });
      }

      const lastPoint = this.dataLabel[this.dataLabel.length - 1];
      const threshold = Math.max(15000, this.lastStatsFrequency * 1000 * 1.5);
      const awayTime = this.lastHiddenTime ? (Date.now() - this.lastHiddenTime) : 0;

      if (awayTime > threshold || !lastPoint || (Date.now() - lastPoint > threshold)) {
        this.loadPreviousData(false);
      } else {
        this.updateChart(undefined, true);
      }
      this.lastHiddenTime = 0;
    }
  }

  @HostListener('window:resize')
  onWindowResize() {
    clearTimeout(this.resizeTimer);
    this.resizeTimer = setTimeout(() => {
      this.chart?.chart?.resize();
      this.grid?.compact();
    }, 200);
  }

  ngOnDestroy() {
    clearTimeout(this.resizeTimer);
    clearTimeout(this.shareAcceptedTimeout);
    clearTimeout(this.shareRejectedTimeout);
    clearTimeout(this.workReceivedTimeout);
    clearInterval(this.staleCheckInterval);
    this.dashboardEditService.isActive$.next(false);
    this.dashboardEditService.editMode$.next(false);
    this.destroy$.next();
    this.destroy$.complete();
    this.grid?.destroy(false);
  }

  private initGridStack(): void {
    // Load hidden widgets before grid init
    const savedHidden = this.storageService.getObject(HIDDEN_WIDGETS_KEY);
    if (Array.isArray(savedHidden)) {
      this.hiddenWidgets = new Set(savedHidden);
    }
    this.dashboardEditService.hiddenWidgets = new Set(this.hiddenWidgets);

    // Stash hidden items out of the container before gridstack initializes
    const container = this.gridStackEl!.nativeElement;
    this.hiddenWidgets.forEach(id => {
      const el = container.querySelector(`[gs-id="${id}"]`) as HTMLElement;
      if (el) {
        el.remove();
        this.stashedWidgets.set(id, el);
      }
    });

    this.grid = GridStack.init({
      column: 24,
      cellHeight: DEFAULT_CELL_HEIGHT,
      margin: 8,
      float: false,
      disableResize: true,
      disableDrag: true,
      animate: false,
      columnOpts: {
        breakpointForWindow: true,
        breakpoints: [
          { w: 768, c: 1 },
          { w: 1200, c: 6 },
        ],
        layout: 'list',
      },
    }, this.gridStackEl!.nativeElement);

    const savedLayout = this.storageService.getObject(DASHBOARD_LAYOUT_KEY);
    this.grid.load(savedLayout ?? this.getInitialLayout());

    setTimeout(() => this.chart?.chart?.resize(), 100);

    this.grid.on('change', () => {
      this.saveLayout();
    });

    this.grid.on('resizestop', (_event: Event, el: GridItemHTMLElement) => {
      if (el.gridstackNode?.id === 'chart') {
        const isMobile = window.innerWidth < 768;
        if (!isMobile && el.gridstackNode.h) {
           el.dataset['desktopH'] = String(el.gridstackNode.h);
        }
        setTimeout(() => this.chart?.chart?.resize(), 100);
      }
    });
  }

  private saveLayout(): void {
    const layout = this.grid.save(false);
    this.storageService.setObject(DASHBOARD_LAYOUT_KEY, layout as object);
  }

  public toggleEditMode(): void {
    this.dashboardEditService.toggleEditMode();
  }

  public resetLayout(): void {
    localStorage.removeItem(DASHBOARD_LAYOUT_KEY);
    localStorage.removeItem(HIDDEN_WIDGETS_KEY);
    this.grid.load(this.getInitialLayout());
  }

  private getInitialLayout(): WidgetDef[] {
    const chartDef = WIDGET_DEFAULTS.find(d => d.id === 'chart');
    if (!chartDef) return WIDGET_DEFAULTS;

    // The old layout set the chart height to 40vh. In gridstack, you need to set the height of 
    // the card, so there's 100px to compensate for the dropdowns and padding.
    const CHART_CHROME_PX = 100;
    const targetPx = (window.innerHeight * 0.40) + CHART_CHROME_PX;
    const chartH = Math.max(chartDef.minH ?? 8, Math.round(targetPx / DEFAULT_CELL_HEIGHT));

    return WIDGET_DEFAULTS.map(widget => {
      const w = { ...widget };
      if (w.id === chartDef.id) {
        w.h = chartH;
      } else if (w.y >= chartDef.y) {
        // Shift everything at or below the chart position
        w.y += chartH;
      }
      return w;
    });
  }

  public isWidgetVisible(id: string): boolean {
    return !this.hiddenWidgets.has(id);
  }

  public toggleWidgetVisibility(id: string): void {
    if (this.hiddenWidgets.has(id)) {
      // Show widget — restore stashed DOM element
      this.hiddenWidgets.delete(id);
      const stashed = this.stashedWidgets.get(id);
      if (stashed) {
        this.stashedWidgets.delete(id);
        this.grid.addWidget(stashed);
      }
    } else {
      // Hide widget — remove from grid and stash the DOM element
      const el = this.gridStackEl!.nativeElement.querySelector(`[gs-id="${id}"]`) as GridItemHTMLElement;
      if (el) {
        this.grid.removeWidget(el, false);
        el.remove();
        this.stashedWidgets.set(id, el);
      }
      this.hiddenWidgets.add(id);
    }
    this.saveHiddenWidgets();
    this.saveLayout();
  }

  private saveHiddenWidgets(): void {
    this.storageService.setObject(HIDDEN_WIDGETS_KEY, [...this.hiddenWidgets]);
    this.dashboardEditService.hiddenWidgets = new Set(this.hiddenWidgets);
  }

  private checkStaleData() {
    if (document.visibilityState === 'hidden') {
      return;
    }
    if (this.lastMessageTime > 0) {
      const now = new Date().getTime();
      const elapsedMs = now - this.lastMessageTime;
      // 5 seconds without a message means connection is stale
      if (elapsedMs > 5000) {
        const durationSeconds = Math.floor(elapsedMs / 1000);
        const current = this.systemInfoError$.value;
        if (current.duration !== durationSeconds) {
          this.ngZone.run(() => {
            this.systemInfoError$.next({ duration: durationSeconds, startTime: this.lastMessageTime });
          });
        }
      }
    }
  }

  private isSensorSupported(labelKey: string, info?: ISystemInfo): boolean {
    switch(labelKey) {
      case 'vrTemp': return info ? (this.lastHasVrTemp || !!info.vrTemp) : this.lastHasVrTemp;
      case 'asicTemp2' : return info ? (this.lastHasAsicTemp2 || !!(info.temp2 && info.temp2 !== -1)) : this.lastHasAsicTemp2;
      case 'fanRpm': return info ? (this.lastHasFanRpm || !!info.fanrpm) : this.lastHasFanRpm;
      case 'fan2Rpm': return info ? (this.lastHasFan2Rpm || !!info.fan2rpm) : this.lastHasFan2Rpm;
      default: return true;
    }
  }

  private createChartDatasets(yAxisID: 'y' | 'y2'): any[] {
    const isY1 = yAxisID === 'y';
    const formControlName = isY1 ? 'chartY1Unit' : 'chartY2Unit';
    const unit = this.form?.get(formControlName)?.value;
    const group = ChartUnitGroups.find(g => g.value === unit);
    const labels = group?.labels || [];
    const isScatter = group?.type === 'scatter';

    const showLine = !isScatter;
    const fill = isY1 && !isScatter;
    const pointRadius = isScatter ? 3 : 2;
    const borderWidth = isScatter ? 0 : 1;

    const documentStyle = getComputedStyle(document.documentElement);
    const textColorSecondary = documentStyle.getPropertyValue('--color-text-secondary').trim() || '#808080';
    const baseColor = isY1
      ? (documentStyle.getPropertyValue('--color-primary').trim() || '#F80421')
      : (documentStyle.getPropertyValue('--chart-axis2-color').trim() || textColorSecondary);
    const mixColor = documentStyle.getPropertyValue('--color-text-main').trim() || '#ffffff';

    const entries = labels
      .filter(label => this.isSensorSupported(label, this.latestInfo))
      .map((labelKey, index) => {
        const label = CHART_LABELS[labelKey as ChartMetric] ?? labelKey;
        return {
          labelKey,
          label,
          index,
          hidden: this.chartHiddenSensors[label] ?? DEFAULT_HIDDEN_SENSORS.has(labelKey)
        };
      });

    // Fill one series, not every series in the group: overlapping translucent
    // fills stack into a solid block. Pick the first *visible* one, so hiding a
    // series from the legend moves the fill on rather than removing it.
    const fillIndex = fill ? entries.findIndex(entry => !entry.hidden) : -1;

    return entries.map(({ labelKey, label, index, hidden }) => {
      const borderColor = (index === 0 || isScatter)
        ? baseColor
        : `color-mix(in srgb, ${baseColor} ${100 - index * 15}%, ${mixColor} ${index * 15}%)`;
      const backgroundColor = `color-mix(in srgb, ${borderColor}, transparent 81%)`;

      return {
        type: 'line',
        label,
        data: this.chartDatasets[labelKey] || (this.chartDatasets[labelKey] = []),
        fill: index === fillIndex,
        backgroundColor,
        borderColor,
        pointBackgroundColor: borderColor,
        pointBorderColor: borderColor,
        tension: 0,
        showLine,
        pointRadius,
        pointHoverRadius: 5,
        borderWidth,
        yAxisID,
        hidden
      };
    });
  }

  /**
   * Move the fill to the first visible series on the filled axis. The legend
   * toggles `hidden` in place without rebuilding the datasets, so the choice
   * made at build time has to be revisited here.
   */
  private refreshChartFill(): void {
    const onFilledAxis = (this.chartData?.datasets ?? []).filter((dataset: any) => dataset.yAxisID === 'y');
    const target = onFilledAxis.find((dataset: any) => !dataset.hidden && dataset.showLine !== false);
    onFilledAxis.forEach((dataset: any) => {
      dataset.fill = (dataset === target && dataset.showLine !== false);
    });
  }

  private rebuildChartDatasets() {
    const datasets = [
      ...this.createChartDatasets('y'),
      ...this.createChartDatasets('y2')
    ];

    if (this.chartData) {
      this.chartData = {
        ...this.chartData,
        labels: this.dataLabel,
        datasets: datasets
      };
    }
  }

  private updateChartColors() {
    const documentStyle = getComputedStyle(document.documentElement);
    const textColorSecondary = documentStyle.getPropertyValue('--color-text-secondary').trim();
    const surfaceBorder = documentStyle.getPropertyValue('--color-border-content').trim();
    const primaryColor = documentStyle.getPropertyValue('--color-primary').trim();
    const axis2Color = documentStyle.getPropertyValue('--chart-axis2-color').trim() || textColorSecondary;

    this.rebuildChartDatasets();

    // Update chart options
    if (this.chartOptions) {
      this.chartOptions.scales.x.ticks.color = textColorSecondary;
      this.chartOptions.scales.x.grid.color = surfaceBorder;
      this.chartOptions.scales.y.ticks.color = primaryColor;
      this.chartOptions.scales.y.grid.color = surfaceBorder;
      // Match each axis to the colour of the series it scales.
      this.chartOptions.scales.y2.ticks.color = axis2Color;
      this.chartOptions.scales.y2.grid.color = surfaceBorder;
    }

    // Force chart update
    this.chartOptions = { ...this.chartOptions };
    this.chartData = { ...this.chartData };
    this.chart?.chart?.update();
  }

  public updateSystem() {
    const form = this.form.getRawValue();

    this.storageService.setItem(HOME_CHART_DATA_SOURCES, JSON.stringify(form));

    this.systemService.updateSystem(this.uri, form)
      .pipe(this.loadingService.lockUIUntilComplete())
      .subscribe({
        next: () => {
          this.loadPreviousData();
        },
        error: (err: HttpErrorResponse) => {
          this.toastr.error('Error.', `Could not save chart source. ${getHttpErrorMessage(err, this.uri)}`);
        }
      });
  }

  private initializeChart() {
    const documentStyle = getComputedStyle(document.documentElement);
    const textColorSecondary = documentStyle.getPropertyValue('--color-text-secondary').trim();
    const surfaceBorder = documentStyle.getPropertyValue('--color-border-content').trim();
    const primaryColor = documentStyle.getPropertyValue('--color-primary').trim();
    const axis2Color = documentStyle.getPropertyValue('--chart-axis2-color').trim() || textColorSecondary;

    this.chartData = {
      labels: this.dataLabel,
      datasets: []
    };
    this.rebuildChartDatasets();

    this.chartOptions = {
      responsive: true,
      animation: false,
      maintainAspectRatio: false,
      onResize: (chart: any, size: { width: number; height: number }) => {
        this.chartWidth = size.width;
        const fontSize = Math.max(8, Math.min(12, Math.round(size.width / 50)));
        const tickFont = { size: fontSize };
        chart.options.scales.x.ticks.font = tickFont;
        chart.options.scales.y.ticks.font = tickFont;
        chart.options.scales.y2.ticks.font = tickFont;
        // Hide x-axis labels when chart is very short to reclaim space
        chart.options.scales.x.ticks.display = size.height > 100;
        this.updateAdaptiveTicks();
      },
      plugins: {
        legend: {
          display: true,
          position: 'top',
          labels: {
              color: textColorSecondary
          },
          onClick: (e: any, legendItem: any, legend: any) => {
            const index = legendItem.datasetIndex;
            const ci = legend.chart;
            if (ci.isDatasetVisible(index)) {
              ci.hide(index);
              legendItem.hidden = true;
            } else {
              ci.show(index);
              legendItem.hidden = false;
            }
            if (this.chartData.datasets[index]) {
              this.chartData.datasets[index].hidden = legendItem.hidden;
              const label = this.chartData.datasets[index].label;
              if (label) {
                this.chartHiddenSensors[label] = !!legendItem.hidden;
                this.storageService.setItem(HOME_CHART_HIDDEN_SENSORS, JSON.stringify(this.chartHiddenSensors));
              }
              this.refreshChartFill();
              ci.update();
            }
          }
        },
        tooltip: {
          filter: (tooltipItem: any) => tooltipItem.raw !== null && tooltipItem.raw !== undefined,
          callbacks: {
            label: function (tooltipItem: any) {
              let label = tooltipItem.dataset.label || '';
              if (label) {
                return label += ': ' + HomeComponent.cbFormatValue(tooltipItem.raw, label);
              } else {
                return tooltipItem.raw;
              }
            }
          }
        },
      },
      interaction: {
        intersect: false,
        mode: 'index'
      },
      scales: {
        x: {
          type: 'time',
          time: {
            tooltipFormat: 'yyyy-MM-dd HH:mm:ss',
            displayFormats: {
              millisecond: 'HH:mm:ss',
              second: 'HH:mm:ss',
              minute: 'HH:mm',
              hour: 'HH:mm',
            }
          },
          ticks: {
            color: textColorSecondary,
            autoSkip: false
          },
          afterBuildTicks: (axis: any) => {
            if (!this.currentInterval) return;

            const ticks = [];
            const start = new Date(axis.min);
            
            // Align start to the unit boundary (human readable)
            start.setMilliseconds(0);
            if (this.currentInterval.unit === 'second') {
              const s = start.getSeconds();
              start.setSeconds(s - (s % this.currentInterval.step));
            } else {
              start.setSeconds(0);
              if (this.currentInterval.unit === 'minute') {
                const m = start.getMinutes();
                start.setMinutes(m - (m % this.currentInterval.step));
              } else {
                start.setMinutes(0);
                if (this.currentInterval.unit === 'hour') {
                  const h = start.getHours();
                  start.setHours(h - (h % this.currentInterval.step));
                } else {
                  start.setHours(0);
                }
              }
            }

            let curr = start.getTime();
            // Start the first tick inside or exactly at the min boundary
            while (curr < axis.min) curr += this.currentInterval.ms;

            while (curr <= axis.max) {
              ticks.push({ value: curr });
              curr += this.currentInterval.ms;
            }
            axis.ticks = ticks;
          },
          grid: {
            color: surfaceBorder,
            drawBorder: false,
            display: true
          }
        },
        y: {
          type: 'linear',
          display: true,
          position: 'left',
          ticks: {
            color: primaryColor,
            callback: (value: number) => {
              const y1Dataset = this.chartData?.datasets?.find((d: any) => d.yAxisID === 'y');
              return y1Dataset?.label ? HomeComponent.cbFormatValue(value, y1Dataset.label, {tickmark: true}) : value.toString();
            }
          },
          grid: {
            color: surfaceBorder,
            drawBorder: false
          },
          suggestedMax: 0
        },
        y2: {
          type: 'linear',
          display: true,
          position: 'right',
          ticks: {
            color: axis2Color,
            callback: (value: number) => {
              const y2Dataset = this.chartData?.datasets?.find((d: any) => d.yAxisID === 'y2');
              return y2Dataset?.label ? HomeComponent.cbFormatValue(value, y2Dataset.label, {tickmark: true}) : value.toString();
            }
          },
          grid: {
            drawOnChartArea: false,
            color: surfaceBorder
          },
          suggestedMax: 80
        }
      }
    };

    this.chartData.labels = this.dataLabel;
  }

  private loadPreviousData(clear: boolean = true) {
    this.isStatsLoaded = false;
    const y1Unit = this.form.get('chartY1Unit')?.value;
    const y2Unit = this.form.get('chartY2Unit')?.value;
    const y1Labels = ChartUnitGroups.find(g => g.value === y1Unit)?.labels || [];
    const y2Labels = ChartUnitGroups.find(g => g.value === y2Unit)?.labels || [];
    const allLabels = Array.from(new Set([...y1Labels, ...y2Labels]));

    // load previous data
    this.stats$ = this.systemService.getStatistics(y1Labels, y2Labels)
      .pipe(shareReplay({ refCount: true, bufferSize: 1 }));

    this.statsSubscription?.unsubscribe();
    this.statsSubscription = this.stats$
      .pipe(takeUntil(this.destroy$))
      .subscribe({
        next: stats => {
          const idxHashrate = stats.labels.indexOf('hashrate');
          const idxPower = stats.labels.indexOf('power');
          const idxTimestamp = stats.labels.indexOf('timestamp');

          stats.labels.forEach((labelKey, labelIdx) => {
            if (labelKey === 'asicVoltage' || labelKey === 'voltage' || labelKey === 'current') {
              stats.statistics.forEach((element: (number | null)[]) => {
                if (element[labelIdx] !== undefined && element[labelIdx] !== null) {
                  element[labelIdx] = element[labelIdx] / 1000;
                }
              });
            }
          });

          this.lastStatsFrequency = 0;
          if (stats.statistics.length >= 2 && idxTimestamp !== -1) {
            const lastTs = stats.statistics[stats.statistics.length - 1][idxTimestamp];
            const firstTs = stats.statistics[0][idxTimestamp];
            if (lastTs !== null && firstTs !== null) {
              const totalDurationMs = lastTs - firstTs;
              this.lastStatsFrequency = Math.floor(totalDurationMs / (stats.statistics.length - 1) / 1000);
            }
          }

          // 1. Gather existing points only if we are not clearing
          const existingPoints = clear ? [] : this.dataLabel.map((timestamp, i) => {
            const values: Record<string, number | null> = {};
            allLabels.forEach(labelKey => {
              values[labelKey] = this.chartDatasets[labelKey]?.[i] ?? null;
            });
            return {
              timestamp,
              hashrate: this.hashrateData[i],
              power: this.powerData[i],
              values
            };
          }).sort((a, b) => a.timestamp - b.timestamp);

          // 2. Always map and sort backend statistics
          const backendPoints = stats.statistics.map((element: (number | null)[]) => {
            const values: Record<string, number | null> = {};
            allLabels.forEach(labelKey => {
              const labelIdx = stats.labels.indexOf(labelKey);
              values[labelKey] = labelIdx !== -1 ? element[labelIdx] : null;
            });
            return {
              timestamp: Date.now() - stats.currentTimestamp + (element[idxTimestamp] ?? 0),
              hashrate: (idxHashrate !== -1 ? element[idxHashrate] : 0.0) ?? 0.0,
              power: (idxPower !== -1 ? element[idxPower] : 0.0) ?? 0.0,
              values
            };
          }).sort((a, b) => a.timestamp - b.timestamp);

          // 3. Determine points to insert (all of them if clearing/empty, otherwise fill gaps)
          const pointsToInsert = existingPoints.length === 0
            ? backendPoints
            : existingPoints.map((p, i) => ({
                start: p.timestamp,
                end: i < existingPoints.length - 1 ? existingPoints[i + 1].timestamp : Date.now()
              })).flatMap(interval => {
                const points = backendPoints.filter(bp => bp.timestamp > interval.start && bp.timestamp < interval.end);
                return points.length >= 3 ? points : [];
              });

          // 4. Update the chart data arrays
          if (clear || pointsToInsert.length > 0) {
            const mergedPoints = clear ? backendPoints : [...existingPoints, ...pointsToInsert]
              .sort((a, b) => a.timestamp - b.timestamp);

            this.clearDataPoints();
            mergedPoints.forEach(p => {
              this.dataLabel.push(p.timestamp);
              this.hashrateData.push(p.hashrate);
              this.powerData.push(p.power);
              allLabels.forEach(labelKey => {
                if (!this.chartDatasets[labelKey]) {
                  this.chartDatasets[labelKey] = [];
                }
                this.chartDatasets[labelKey].push(p.values[labelKey] ?? null);
              });
            });
          }

          this.limitDataPoints(this.latestInfo?.statsFrequency || 0);
          this.rebuildChartDatasets();
          this.updateChart(undefined, true);
          this.isStatsLoaded = true;

          if (!this.liveDataStarted) {
            this.liveDataStarted = true;
            this.startGetLiveData();
          }
        },
        error: () => {
          this.rebuildChartDatasets();
          this.updateChart(undefined, true);
          this.isStatsLoaded = true;
          if (!this.liveDataStarted) {
            this.liveDataStarted = true;
            this.startGetLiveData();
          }
        }
      });
  }

  static isSameAxisUnit(label1: string | undefined, label2: string | undefined) {
    if (!label1 || !label2) return false;
    return this.getSettingsForLabel(label1).suffix == this.getSettingsForLabel(label2).suffix;
  }

  private startGetLiveData() {
    this.info$ = this.liveDataService.info$.pipe(
      map(info => {
        // Apply component-specific mapping
        const processed = { ...info };
        processed.voltage = processed.voltage / 1000;
        processed.current = processed.current / 1000;
        processed.coreVoltageActual = processed.coreVoltageActual / 1000;
        processed.coreVoltage = processed.coreVoltage / 1000;
        return processed;
      }),
      tap(info => {
        this.latestInfo = info;
        this.lastMessageTime = new Date().getTime();
        // Clear error indicators if data is flowing
        const systemInfoError = this.systemInfoError$.value;
        if (!!systemInfoError.duration) {
          this.systemInfoError$.next({ duration: 0, startTime: null });
        }

        this.maxPower = Math.max(info.maxPower || 0, info.power || 0);
        this.nominalVoltage = info.nominalVoltage || 5;
        this.maxTemp = Math.max(75, info.temp || 0, info.temp2 || 0, info.temptarget || 0);
        this.maxRpm = Math.max(7000, info.fanrpm || 0, info.fan2rpm || 0);
        this.maxFrequency = Math.max(800, info.actualFrequency || info.frequency || 0);
        this.statsLimit = info.statsLimit || 720;


        this.updateDomainSparklines(info);

        this.updateChartDataSources(info);

        this.efficiency = this.calculateEfficiency(info, 'hashRate');
        this.efficiencyAverage = this.calculateEfficiency(info, 'hashRate_1m');
        this.expectedEfficiency = this.calculateEfficiency(info, 'expectedHashrate');
        this.networkDifficultyPercentage = this.getNetworkDifficultyPercentage(info);
        this.payoutPercentage = this.getPayoutPercentage(info);

        const preferredPool: PoolLabel = info.useFallbackStratum === 1 ? 'Fallback' : 'Primary';
        const activePool: PoolLabel = info.isUsingFallbackStratum === 1 ? 'Fallback' : 'Primary';

        // Keep a manual selection until its preference is acknowledged by the device.
        if (this.targetPoolLabel === preferredPool) {
          this.targetPoolLabel = null;
        }

        // Automatic failover changes the active pool without changing the preference.
        this.activePoolLabel = this.targetPoolLabel ?? activePool;
        const isCurrentlyFallback = activePool === 'Fallback';
        this.activePoolURL = isCurrentlyFallback ? info.fallbackStratumURL : info.stratumURL;
        this.activePoolUser = isCurrentlyFallback ? info.fallbackStratumUser : info.stratumUser;
        this.activePoolPort = isCurrentlyFallback ? info.fallbackStratumPort : info.stratumPort;
        this.activePoolShareWarning = !!(isCurrentlyFallback ? info.fallbackStratumShareWarning : info.stratumShareWarning);
        this.activePoolTLS = !!(isCurrentlyFallback ? info.fallbackStratumTLS : info.stratumTLS);
        const activeProtocol = isCurrentlyFallback ? info.fallbackStratumProtocol : info.stratumProtocol;
        if (activeProtocol === 'SV2') {
          const channelType = isCurrentlyFallback ? info.fallbackStratumV2ChannelType : info.stratumV2ChannelType;
          this.activePoolProtocol = channelType === 'standard' ? 'SV2 Standard Channel' : 'SV2 Extended Channel';
        } else {
          this.activePoolProtocol = 'SV1';
        }
        this.responseTime = info.responseTime;

        this.orderedCoinbaseOutputs = this.getOrderedCoinbaseOutputs(info);

        const totalShares = info.sharesAccepted + info.sharesRejected;
        this.sortedRejectionReasons = [...(info.sharesRejectedReasons ?? [])]
          .sort((a, b) => b.count - a.count)
          .map(reason => ({
            ...reason,
            percentage: totalShares > 0 ? (reason.count / totalShares) * 100 : 0
          }));

        // Only collect and update chart data if there's no power fault
        // and at most once every second, AND after stats are loaded to maintain order
        const now = new Date().getTime();
        if (!info.power_fault && this.isStatsLoaded && (now - this.lastChartUpdate >= 1000)) {
          this.lastChartUpdate = now;

          const y1Unit = this.form.get('chartY1Unit')?.value;
          const y2Unit = this.form.get('chartY2Unit')?.value;
          const y1Labels = ChartUnitGroups.find(g => g.value === y1Unit)?.labels || [];
          const y2Labels = ChartUnitGroups.find(g => g.value === y2Unit)?.labels || [];

          this.dataLabel.push(now);
          this.hashrateData.push(info.hashRate || 0);
          this.powerData.push(info.power || 0);

          const currentSharesAccepted = info.sharesAccepted;
          const currentSharesRejected = info.sharesRejected;
          const hasNewShare = (this.lastSharesAcceptedCount !== -1 && currentSharesAccepted > this.lastSharesAcceptedCount) ||
                              (this.lastSharesRejectedCount !== -1 && currentSharesRejected > this.lastSharesRejectedCount);

          Array.from(new Set([...y1Labels, ...y2Labels])).forEach(labelKey => {
            if (!this.chartDatasets[labelKey]) {
              this.chartDatasets[labelKey] = [];
            }
            let val: number | null;
            if (labelKey === 'responseTimeMin') {
              const minVal = info.responseTimeMin && info.responseTimeMin > 0 ? info.responseTimeMin : info.responseTime;
              val = (hasNewShare && minVal > 0) ? minVal : null;
            } else if (labelKey === 'responseTimeMax') {
              const maxVal = info.responseTimeMax && info.responseTimeMax > 0 ? info.responseTimeMax : info.responseTime;
              val = (hasNewShare && maxVal > 0) ? maxVal : null;
            } else if (labelKey === 'difficulty') {
              val = (hasNewShare && info.difficulty && info.difficulty > 0) ? info.difficulty : null;
            } else {
              val = HomeComponent.getDataForLabel(labelKey, info);
            }
            this.chartDatasets[labelKey].push(val);
          });

          this.limitDataPoints(info.statsFrequency);

          if (document.visibilityState !== 'hidden') {
            this.updateChart(info);
          }
        }

        const currentSharesAccepted = info.sharesAccepted;
        if (this.lastSharesAcceptedCount !== -1 && currentSharesAccepted > this.lastSharesAcceptedCount) {
          this.flashShareAccepted = true;
          clearTimeout(this.shareAcceptedTimeout);
          this.ngZone.runOutsideAngular(() => {
            this.shareAcceptedTimeout = setTimeout(() => {
              this.flashShareAccepted = false;
              this.cd.markForCheck();
            }, 500);
          });
        }
        this.lastSharesAcceptedCount = currentSharesAccepted;

        const currentSharesRejected = info.sharesRejected;
        if (this.lastSharesRejectedCount !== -1 && currentSharesRejected > this.lastSharesRejectedCount) {
          this.flashShareRejected = true;
          clearTimeout(this.shareRejectedTimeout);
          this.ngZone.runOutsideAngular(() => {
            this.shareRejectedTimeout = setTimeout(() => {
              this.flashShareRejected = false;
              this.cd.markForCheck();
            }, 500);
          });
        }
        this.lastSharesRejectedCount = currentSharesRejected;

        const currentWorkReceived = info.workReceived ?? 0;
        if (this.lastWorkReceived !== -1 && currentWorkReceived > this.lastWorkReceived) {
          this.flashWorkReceived = true;
          clearTimeout(this.workReceivedTimeout);
          this.ngZone.runOutsideAngular(() => {
            this.workReceivedTimeout = setTimeout(() => {
              this.flashWorkReceived = false;
              this.cd.markForCheck();
            }, 500);
          });
        }
        this.lastWorkReceived = currentWorkReceived;
        this.cd.markForCheck();
      }),
      map(info => {
        const formatted = { ...info };
        formatted.power = parseFloat(formatted.power.toFixed(1));
        formatted.voltage = parseFloat(formatted.voltage.toFixed(1));
        formatted.current = parseFloat(formatted.current.toFixed(1));
        formatted.coreVoltageActual = parseFloat(formatted.coreVoltageActual.toFixed(2));
        formatted.coreVoltage = parseFloat(formatted.coreVoltage.toFixed(2));
        formatted.temp = parseFloat(formatted.temp.toFixed(1));
        formatted.temp2 = parseFloat(formatted.temp2.toFixed(1));
        formatted.responseTime = parseFloat(formatted.responseTime.toFixed(1));
        if (formatted.responseTimeMin !== undefined) {
          formatted.responseTimeMin = parseFloat(formatted.responseTimeMin.toFixed(1));
        }
        if (formatted.responseTimeMax !== undefined) {
          formatted.responseTimeMax = parseFloat(formatted.responseTimeMax.toFixed(1));
        }

        return formatted;
      }),
      shareReplay({ refCount: true, bufferSize: 1 })
    );

    const asicSettings$ = this.systemService.getAsicSettings().pipe(
      catchError(() => of(undefined)),
      startWith(undefined)
    );

    combineLatest([this.info$, this.systemInfoError$, asicSettings$])
      .pipe(takeUntil(this.destroy$))
      .subscribe(([info, systemInfoError, asicSettings]) => {
        this.handleSystemMessages(info, systemInfoError, asicSettings?.frequencyOptions);
        this.setTitle(info, systemInfoError);
        this.cd.markForCheck();
      });

    this.info$.pipe(first(), takeUntil(this.destroy$)).subscribe(() => {
      this.loadingService.loading$.next(false);
    });

    this.quickLink$ = this.info$.pipe(
      map(info => {
        const isFallbackPool = !!info.isUsingFallbackStratum;
        const url = isFallbackPool ? info.fallbackStratumURL : info.stratumURL;
        const user = isFallbackPool ? info.fallbackStratumUser : info.stratumUser;
        return this.quickLinkService.getQuickLink(url, user);
      })
    );

    this.pools$ = this.info$
      .pipe(map(info => {
        const result: SelectOption<PoolLabel>[] = [];
        if (info.stratumURL) {
          result.push({ label: 'Primary', value: 'Primary' });
        }
        if (info.fallbackStratumURL) {
          result.push({ label: 'Fallback', value: 'Fallback' });
        }
        return result;
      }));
  }

  onPoolChange(event: { originalEvent?: Event; value: PoolLabel }) {
    if (this.isChangingPool) return;
    const targetIsFallback = event.value === 'Fallback';
    const useFallbackStratum = Number(targetIsFallback);
    this.isChangingPool = true;
    this.targetPoolLabel = event.value;
    this.activePoolLabel = event.value;

    this.systemService.updateSystem('', { useFallbackStratum })
      .pipe(
        this.loadingService.lockUIUntilComplete(),
        finalize(() => {
          this.isChangingPool = false;
        })
      )
      .subscribe({
        next: () => {
          this.toastr.success(`Switched to ${event.value} pool`);
        },
        error: (err: HttpErrorResponse) => {
          this.isChangingPool = false;
          this.targetPoolLabel = null;
          this.toastr.error(`Error during pool change: ${getHttpErrorMessage(err, this.uri)}`);
        }
      });
  }

  public dismissBlockFound(): void {
    this.systemService.dismissBlockFound()
      .pipe(
        this.loadingService.lockUIUntilComplete()
      )
      .subscribe({
        next: () => {
          this.toastr.success('Block found notification dismissed');
        },
        error: (err: HttpErrorResponse) => {
          this.toastr.error(`Error dismissing notification: ${getHttpErrorMessage(err, this.uri)}`);
        }
      });
  }

  private setTitle(info: ISystemInfo, systemInfoError: ISystemInfoError) {
    const parts = [this.pageDefaultTitle];

    if (info.showNewBlock) {
      parts.push('Block found 🎉');
    } else if (!!systemInfoError.duration) {
      parts.push('Unable to reach the device');
    } else {
      parts.push(
        info.hostname,
        (info.hashRate ? HashSuffixPipe.transform(info.hashRate) : ''),
        (info.temp ? `${info.temp}${info.temp2 > -1 ? `/${info.temp2}` : ''}${info.vrTemp ? `/${info.vrTemp}` : ''} °C` : ''),
        (!info.power_fault ? `${info.power} W` : ''),
        (info.bestDiff ? DiffSuffixPipe.transform(info.bestDiff) : ''),
      );
    }

    this.titleService.setTitle(parts.filter(Boolean).join(' • '));
  }

  getRejectionExplanation(reason: string): string | null {
    return this.shareRejectReasonsService.getExplanation(reason);
  }

  trackByReason(_index: number, item: { message: string, count: number }) {
    return item.message; //Track only by message
  }

  hasCoinbaseVisibility(info: ISystemInfo): boolean {
    return info.blockHeight > 0;
  }

  // Pools that pay miners directly from the coinbase can push the user's own output far down
  // the list, so lift it to the top. Outputs beyond the firmware's capacity are not in this
  // array at all; they are summarised by coinbaseOthersCount / coinbaseOthersValueSatoshis.
  getOrderedCoinbaseOutputs(info: ISystemInfo): ISystemInfo['coinbaseOutputs'] {
    const outputs = info.coinbaseOutputs ?? [];
    if (outputs.length <= 1) return outputs;

    const isUserOutput = (o: any) => o.isUserOutput === 1;

    const userOutputs = outputs.filter(isUserOutput);
    if (!userOutputs.length) return outputs;

    return [...userOutputs, ...outputs.filter(o => !isUserOutput(o))];
  }


  getPayoutPercentage(info: ISystemInfo) {
    if ((info.coinbasePayoutStatus === 'verified' || info.coinbasePayoutStatus === 'not_found') && info.coinbaseValueTotalSatoshis) {
      return (info.coinbaseValueUserSatoshis ?? 0) / info.coinbaseValueTotalSatoshis * 100;
    }
    return -1;
  }

  public handleSystemMessages(info: ISystemInfo, systemInfoError: ISystemInfoError, frequencyOptions?: number[]) {
    const updateMessage = (
      condition: boolean,
      type: MessageType,
      severity: ISystemMessage['severity'],
      text: string
    ) => {
      const existingIndex = this.messages.findIndex(msg => msg.type === type);

      if (condition) {
        if (existingIndex === -1) {
          this.messages.push({ type, severity, text });
        } else {
          if (this.messages[existingIndex].text !== text) {
            this.messages[existingIndex].text = text;
            this.messages[existingIndex].severity = severity;
          }
        }
      } else {
        if (existingIndex !== -1) {
          this.messages.splice(existingIndex, 1);
        }
      }
    };

    updateMessage(!!systemInfoError.duration, 'SYSTEM_INFO_ERROR', 'error', `Unable to reach the device for ${DateAgoPipe.transform(systemInfoError.duration, { strict: true })}`);
    updateMessage(!!(info as any).miningPaused, 'MINING_PAUSED', 'warn', 'Mining is paused');
    updateMessage(!!info.overheat_mode, 'DEVICE_OVERHEAT', 'error', 'Device has overheated - See settings');
    updateMessage(!!info.power_fault, 'POWER_FAULT', 'error', `${info.power_fault} Check your Power Supply.`);
    updateMessage(!!info.hardware_fault, 'HARDWARE_FAULT', 'error', `${info.hardware_fault}`);
    updateMessage(!!info.mining_fault, 'MINING_FAULT', 'error', `${info.mining_fault}`);
    updateMessage(isFrequencyLow(info.frequency, frequencyOptions), 'FREQUENCY_LOW', 'warn', 'Device frequency is set low - See settings');
    if (info.useFallbackStratum === 0) {
      if (info.isUsingFallbackStratum === 0) {
        updateMessage(false, 'FALLBACK_STRATUM', 'info', '');
      } else {
        const primaryEndpoint = info.stratumPort ? `${info.stratumURL}:${info.stratumPort}` : (info.stratumURL || 'unknown');
        const reason = info.primaryPoolError || 'Pool unreachable';
        const text = `Primary pool (${primaryEndpoint}): ${reason} - mining on fallback pool.`;
        updateMessage(true, 'FALLBACK_STRATUM', 'warn', text);
      }
    } else {
      if (info.isUsingFallbackStratum === 0) {
        const fallbackEndpoint = info.fallbackStratumPort ? `${info.fallbackStratumURL}:${info.fallbackStratumPort}` : (info.fallbackStratumURL || 'unknown');
        updateMessage(true, 'FALLBACK_STRATUM', 'warn', `Fallback pool (${fallbackEndpoint}): Pool unreachable - mining on primary pool.`);
      } else {
        updateMessage(true, 'FALLBACK_STRATUM', 'info', 'Mining on fallback pool by user preference.');
      }
    }
    updateMessage(!!(info.poolDifficulty > 0 && info.asicDifficulty && info.poolDifficulty < info.asicDifficulty), 'POOL_DIFFICULTY_LOW', 'warn', `Pool difficulty (${info.poolDifficulty}) is below ASIC difficulty (${info.asicDifficulty}).`);
    if (info.coinbaseOutputs && info.coinbaseOutputs.length > 0) {
      let percentage = this.getPayoutPercentage(info);
      const warn = this.activePoolShareWarning;
      updateMessage(warn && percentage > 0 && percentage < 95, 'NOT_SOLO_MINING', 'warn', `Your share of the mining reward is only ${percentage.toFixed(1)}%`);
      updateMessage(warn && info.coinbasePayoutStatus === 'not_found', 'NO_MINING_REWARD', 'warn', `You don't have a share in the mining reward`);
    }
  }

  private calculateEfficiency(info: ISystemInfo, key: 'hashRate' | 'hashRate_1m' | 'expectedHashrate'): number {
    const hashrate = info[key];
    if (info.power_fault || hashrate <= 0) {
      return 0;
    }
    return info.power / (hashrate / 1_000);
  }

  public getNetworkDifficultyPercentage(info: ISystemInfo): string {
    if (!info.networkDifficulty || info.networkDifficulty === 0) return '0';
    const percentage = (info.bestDiff / info.networkDifficulty) * 100;
    // Show 2 significant digits
    return percentage < 10 ? percentage.toPrecision(2) : percentage.toFixed(1);
  }

  private updateDomainSparklines(info: ISystemInfo): void {
    const asics = info.hashrateMonitor?.asics;
    if (!asics || !asics.length) {
      return;
    }

    const asicsCount = asics.length;
    const domainsCount = asics[0]?.domains?.length ?? 0;
    if (domainsCount === 0) {
      return;
    }

    const expected = info.expectedHashrate || 0;
    const nominal = (expected > 0 && asicsCount > 0 && domainsCount > 0)
      ? expected / (asicsCount * domainsCount)
      : 1;
    const power = HashSuffixPipe.getPower(nominal);
    const suffix = HashSuffixPipe.getSuffix(power);
    const viewportHeight = nominal * 1.5;
    this.sparklineViewBox = `0 0 100 ${viewportHeight.toFixed(2)}`;

    const nominalY = nominal;
    const rows: SparklineAsicRow[] = [];

    for (let a = 0; a < asicsCount; a++) {
      const domains = asics[a].domains || [];
      const errorCount = asics[a].errorCount ?? 0;
      const cells: SparklineDomainCell[] = [];

      for (let d = 0; d < domainsCount; d++) {
        const history = this.liveDataService?.domainHistory?.[a]?.[d] ?? [domains[d] ?? 0];
        const currentVal = domains[d] ?? 0;

        let path = '';
        const pts = history.length === 1 ? [history[0], history[0]] : history;
        const nPts = pts.length;
        if (nPts >= 2) {
          for (let k = 0; k < nPts; k++) {
            const px = (k / (nPts - 1)) * 100;
            const py = (pts[k] != null && !isNaN(pts[k])) ? pts[k] : 0;
            path += (k === 0 ? 'M ' : ' L ') + px.toFixed(1) + ' ' + py.toFixed(2);
          }
        }

        const pct = nominal > 0 ? Math.round((currentVal / nominal) * 100) : 0;
        const valStr = HashSuffixPipe.transform(currentVal, { hideUnit: true, power });
        const title = asicsCount > 1 ? `ASIC ${a + 1} • Domain ${d + 1}` : `Domain ${d + 1}`;
        const errorLine = errorCount > 0 ? `\nErrors: ${errorCount}` : '';
        const tooltip = `${title}\n${valStr} ${suffix} (${pct}% target)${errorLine}`;

        cells.push({
          id: `${a}-${d}`,
          domainNumber: d + 1,
          hashrate: valStr,
          nominalY,
          path,
          tooltip
        });
      }

      rows.push({
        id: `asic-${a}`,
        label: `${a + 1}`,
        cells
      });
    }

    this.sparklineAsicRows = rows;
    this.cd.markForCheck();
  }

  private updateChartUnitGroups() {
    this.chartUnitGroups = ChartUnitGroups.map(group => {
      return {
        ...group,
        labels: group.labels.filter(label => this.isSensorSupported(label))
      };
    }).filter(group => group.labels.length > 0 || group.value === 'none');
  }

  private updateChartDataSources(info: ISystemInfo) {
    const hasVrTemp = this.isSensorSupported('vrTemp', info);
    const hasAsicTemp2 = this.isSensorSupported('asicTemp2', info);
    const hasFanRpm = this.isSensorSupported('fanRpm', info);
    const hasFan2Rpm = this.isSensorSupported('fan2Rpm', info);

    if (
      this.lastHasVrTemp !== hasVrTemp ||
      this.lastHasAsicTemp2 !== hasAsicTemp2 ||
      this.lastHasFanRpm !== hasFanRpm ||
      this.lastHasFan2Rpm !== hasFan2Rpm ||
      this.chartDataSources.length === 0
    ) {
      this.lastHasVrTemp = hasVrTemp;
      this.lastHasAsicTemp2 = hasAsicTemp2;
      this.lastHasFanRpm = hasFanRpm;
      this.lastHasFan2Rpm = hasFan2Rpm;

      this.chartDataSources = (Object.keys(CHART_LABELS) as ChartMetric[])
        .filter(key => this.isSensorSupported(key))
        .map(key => ({ name: CHART_LABELS[key], value: key }));

      this.updateChartUnitGroups();
      this.rebuildChartDatasets();
    }
  }

  public clearDataPoints() {
    this.isStatsLoaded = false;
    this.dataLabel.length = 0;
    this.hashrateData.length = 0;
    this.powerData.length = 0;
    this.chartDatasets = {};
    const y1Unit = this.form.get('chartY1Unit')?.value;
    const y2Unit = this.form.get('chartY2Unit')?.value;
    const y1Labels = ChartUnitGroups.find(g => g.value === y1Unit)?.labels || [];
    const y2Labels = ChartUnitGroups.find(g => g.value === y2Unit)?.labels || [];
    for (const label of y1Labels) this.chartDatasets[label] = [];
    for (const label of y2Labels) this.chartDatasets[label] = [];
    this.rebuildChartDatasets();
  }

  private updateChart(info?: ISystemInfo, forceScaleUpdate: boolean = false) {
    const y1Unit = this.form.get('chartY1Unit')?.value;
    const y2Unit = this.form.get('chartY2Unit')?.value;
    const y1Labels = ChartUnitGroups.find(g => g.value === y1Unit)?.labels || [];
    const y2Labels = ChartUnitGroups.find(g => g.value === y2Unit)?.labels || [];

    this.chartOptions.scales.y.display = (y1Unit !== 'none');
    this.chartOptions.scales.y2.display = (y2Unit !== 'none');

    // Scaling logic
    const currentInfo = info || this.latestInfo;
    if (currentInfo) {
      const statsFrequency = currentInfo.statsFrequency || 0;
      const currentBucket = statsFrequency > 0 ? Math.floor(currentInfo.uptimeSeconds / statsFrequency) : currentInfo.uptimeSeconds;

      if (forceScaleUpdate || currentBucket !== this.lastBucket) {
        this.chartOptions.scales.y.suggestedMin = undefined;
        this.chartOptions.scales.y2.suggestedMin = undefined;

        const y1Label = y1Labels.length > 0 ? y1Labels[0] : 'none';
        const y2Label = y2Labels.length > 0 ? y2Labels[0] : 'none';

        this.chartOptions.scales.y.type = (y1Unit === 'difficulty') ? 'logarithmic' : 'linear';
        this.chartOptions.scales.y2.type = (y2Unit === 'difficulty') ? 'logarithmic' : 'linear';

        this.chartOptions.scales.y.min = this.getMinForLabel(y1Label);
        this.chartOptions.scales.y2.min = this.getMinForLabel(y2Label);

        this.chartOptions.scales.y.suggestedMax = this.getSuggestedMaxForLabel(y1Label, currentInfo);
        this.chartOptions.scales.y2.suggestedMax = this.getSuggestedMaxForLabel(y2Label, currentInfo);

        this.lastBucket = currentBucket;
      }
    }

    this.updateAdaptiveTicks();
    this.chartData = { ...this.chartData };
    this.chart?.refresh();
  }

  public limitDataPoints(statsFrequency: number = 0) {
    const limit = this.statsLimit;
    if (this.dataLabel.length <= limit) return;

    const statsFrequencyMs = (statsFrequency || 30) * 1000;
    const windowDurationMs = limit * statsFrequencyMs;

    const currentSpan = this.dataLabel[this.dataLabel.length - 1] - this.dataLabel[0];
    if (currentSpan >= windowDurationMs) {
      const excess = this.dataLabel.length - limit;
      if (excess > 0) {
        this.dataLabel.splice(0, excess);
        this.hashrateData.splice(0, excess);
        this.powerData.splice(0, excess);
        Object.keys(this.chartDatasets).forEach(k => {
          this.chartDatasets[k].splice(0, excess);
        });
      }
    }

    while (this.dataLabel.length > limit) {
      // Option B: Chart is crowded. Binary search for the densest region.
      // We initialize search range from index 1 to length - 2 to protect the oldest point (index 0) 
      // and newest point (index length - 1) from being deleted, preserving chart boundaries.
      let low = 1;
      let high = this.dataLabel.length - 2;
      while (high - low > 1) {
        const midTime = (this.dataLabel[low] + this.dataLabel[high]) / 2;
        
        let split = low;
        for (let i = low; i <= high; i++) {
          if (this.dataLabel[i] >= midTime) {
            split = i;
            break;
          }
        }

        // Ensure we make progress even if multiple points have the same timestamp
        if (split === low) split++;
        if (split > high) split = high;

        const leftCount = split - low;
        const rightCount = high - split + 1;

        if (leftCount > rightCount) {
           high = split - 1;
        } else {
           low = split;
        }
      }
      
      const rMin = this.chartDatasets['responseTimeMin'];
      const rMax = this.chartDatasets['responseTimeMax'];
      const diff = this.chartDatasets['difficulty'];
      const removedMin = rMin?.[low];
      const removedMax = rMax?.[low];
      const removedDiff = diff?.[low];

      // Remove point at index 'low'.
      this.dataLabel.splice(low, 1);
      this.hashrateData.splice(low, 1);
      this.powerData.splice(low, 1);
      Object.keys(this.chartDatasets).forEach(k => {
        this.chartDatasets[k].splice(low, 1);
      });

      // Merge into successor (which shifted into index 'low')
      if (rMin && removedMin != null) {
        const currentMin = rMin[low];
        if (currentMin == null || removedMin < currentMin) {
          rMin[low] = removedMin;
        }
      }
      if (rMax && removedMax != null) {
        const currentMax = rMax[low];
        if (currentMax == null || removedMax > currentMax) {
          rMax[low] = removedMax;
        }
      }
      if (diff && removedDiff != null) {
        const currentDiff = diff[low];
        if (currentDiff == null || removedDiff > currentDiff) {
          diff[low] = removedDiff;
        }
      }
    }

    if (this.chartData && document.visibilityState !== 'hidden') {
      this.chartData = { ...this.chartData };
    }
  }

  public updateAdaptiveTicks() {
    if (this.dataLabel.length < 2) return;

    const totalSpanMs = this.dataLabel[this.dataLabel.length - 1] - this.dataLabel[0];
    const maxTicks = Math.min(16, Math.max(3, Math.floor(this.chartWidth / 80)));

    this.currentInterval = HomeComponent.ADAPTIVE_TICK_INTERVALS.find(i => totalSpanMs / i.ms < maxTicks + 1) || 
                           HomeComponent.ADAPTIVE_TICK_INTERVALS[HomeComponent.ADAPTIVE_TICK_INTERVALS.length - 1];
    
    const xAxis = (this.chartOptions.scales as any).x;
    if (xAxis.time.unit !== this.currentInterval.unit || xAxis.time.stepSize !== this.currentInterval.step) {
      xAxis.time.unit = this.currentInterval.unit;
      xAxis.time.stepSize = this.currentInterval.step;
    }
  }

  public getMinForLabel(label: string | undefined): number | undefined {
    if (!label) return undefined;
    const metric = CHART_LABEL_TO_METRIC[label] || (label as ChartMetric);
    switch (metric) {
      case 'responseTimeMin':
      case 'responseTimeMax':  return 0;
      case 'difficulty':       return undefined;
      default:                 return undefined;
    }
  }

  public getSuggestedMaxForLabel(label: string | undefined, info: ISystemInfo): number {
    if (!label) return 0;
    const metric = CHART_LABEL_TO_METRIC[label] || (label as ChartMetric);
    switch (metric) {
      case 'hashrate':
      case 'hashrate_1m':
      case 'hashrate_10m':
      case 'hashrate_1h':      return info.expectedHashrate;
      case 'errorPercentage':  return 1;
      case 'asicTemp':
      case 'asicTemp2':        return this.maxTemp;
      case 'vrTemp':           return this.maxTemp + 25;
      case 'asicVoltage':      return info.coreVoltage;
      case 'voltage':          return info.nominalVoltage + .5;
      case 'power':            return this.maxPower;
      case 'current':          return this.maxPower / info.coreVoltage;
      case 'fanSpeed':         return 100;
      case 'fanRpm':
      case 'fan2Rpm':          return 7000;
      case 'responseTimeMin':
      case 'responseTimeMax':  return 50;
      case 'difficulty':       return 10000;
      default:                 return 0;
    }
  }

  static getDataForLabel(label: string | undefined, info: ISystemInfo): number {
    if (!label) return 0.0;
    const metric = CHART_LABEL_TO_METRIC[label] || (label as ChartMetric);
    switch (metric) {
      case 'hashrate':           return info.hashRate;
      case 'hashrate_1m':        return info.hashRate_1m;
      case 'hashrate_10m':       return info.hashRate_10m;
      case 'hashrate_1h':        return info.hashRate_1h;
      case 'errorPercentage':    return info.errorPercentage;
      case 'asicTemp':           return info.temp;
      case 'asicTemp2':          return info.temp2;
      case 'vrTemp':             return info.vrTemp;
      case 'asicVoltage':        return info.coreVoltageActual;
      case 'voltage':            return info.voltage;
      case 'power':              return info.power;
      case 'current':            return info.current;
      case 'fanSpeed':           return info.fanspeed;
      case 'fanRpm':             return info.fanrpm;
      case 'fan2Rpm':            return info.fan2rpm;
      case 'wifiRssi':           return info.wifiRSSI;
      case 'freeHeap':           return info.freeHeap;
      case 'responseTimeMin':    return info.responseTimeMin ?? info.responseTime;
      case 'responseTimeMax':    return info.responseTimeMax ?? info.responseTime;
      case 'difficulty':         return info.difficulty && info.difficulty > 0 ? info.difficulty : 0;
      default:                   return 0.0;
    }
  }

  static getSettingsForLabel(label: string): {suffix: string; precision: number} {
    const metric = CHART_LABEL_TO_METRIC[label] || (label as ChartMetric);
    switch (metric) {
      case 'hashrate':
      case 'hashrate_1m':
      case 'hashrate_10m':
      case 'hashrate_1h':      return {suffix: ' H/s', precision: 0};
      case 'errorPercentage':  return {suffix: ' %', precision: 2};
      case 'asicTemp':
      case 'asicTemp2':        return {suffix: ' °C', precision: 1};
      case 'vrTemp':           return {suffix: ' °C', precision: 1};
      case 'asicVoltage':      return {suffix: ' V', precision: 1};
      case 'voltage':          return {suffix: ' V', precision: 1};
      case 'power':            return {suffix: ' W', precision: 1};
      case 'current':          return {suffix: ' A', precision: 1};
      case 'fanSpeed':         return {suffix: ' %', precision: 1};
      case 'fanRpm':
      case 'fan2Rpm':          return {suffix: ' rpm', precision: 0};
      case 'wifiRssi':         return {suffix: ' dBm', precision: 0};
      case 'freeHeap':         return {suffix: ' B', precision: 0};
      case 'responseTimeMin':
      case 'responseTimeMax':  return {suffix: ' ms', precision: 1};
      case 'difficulty':       return {suffix: ' diff', precision: 0};
      default:                 return {suffix: '', precision: 0};
    }
  }

  static cbFormatValue(value: number, datasetLabel: string, args?: any): string {
    if (value === undefined || value === null) return '';
    const metric = CHART_LABEL_TO_METRIC[datasetLabel] || (datasetLabel as ChartMetric);
    switch (metric) {
      case 'hashrate':
      case 'hashrate_1m':
      case 'hashrate_10m':
      case 'hashrate_1h':
        return HashSuffixPipe.transform(value, args);
      case 'freeHeap':
        return ByteSuffixPipe.transform(value, args);
      case 'difficulty':
        if (args?.tickmark) {
          if (value <= 0) return '';
          const log = Math.log10(value);
          if (Math.abs(log - Math.round(log)) > 1e-9) {
            return '';
          }
          return DiffSuffixPipe.transform(value).replace(/\.00(?=\s|$)/, '');
        }
        return DiffSuffixPipe.transform(value);
      default:
        const settings = HomeComponent.getSettingsForLabel(metric);
        return value.toLocaleString(undefined, { useGrouping: false, maximumFractionDigits: args?.tickmark ? undefined : settings.precision }) + settings.suffix;
    }
  }
}
