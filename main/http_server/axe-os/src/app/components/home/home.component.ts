import { Component, OnInit, ViewChild, Input, OnDestroy, ElementRef, HostListener, effect, NgZone, ChangeDetectionStrategy, ChangeDetectorRef } from '@angular/core';
import { map, Observable, shareReplay, tap, first, Subject, takeUntil, BehaviorSubject, combineLatest, finalize, catchError, of, startWith } from 'rxjs';
import { HttpErrorResponse } from '@angular/common/http';
import { getHttpErrorMessage } from 'src/app/utils/error-handler';
import { isFrequencyLow } from 'src/app/utils/common-functions';
import { FormsModule } from '@angular/forms';
import { ToastrService } from 'ngx-toastr';
import { DateAgoPipe } from 'src/app/pipes/date-ago.pipe';
import { HashSuffixPipe } from 'src/app/pipes/hash-suffix.pipe';
import { DiffSuffixPipe } from 'src/app/pipes/diff-suffix.pipe';
import { QuicklinkService } from 'src/app/services/quicklink.service';
import { ShareRejectionExplanationService } from 'src/app/services/share-rejection-explanation.service';
import { LoadingService } from 'src/app/services/loading.service';
import { SystemApiService } from 'src/app/services/system.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { LayoutService } from 'src/app/layout/service/app.layout.service';
import { SystemInfo as ISystemInfo } from 'src/app/generated/models';
import { Title } from '@angular/platform-browser';
import { SelectOption } from 'src/app/models/select-option.model';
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
import { HomeChartComponent } from './home-chart/home-chart.component';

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

const DASHBOARD_LAYOUT_KEY = 'DASHBOARD_LAYOUT_V1';
const HIDDEN_WIDGETS_KEY = 'DASHBOARD_HIDDEN_WIDGETS';
const DEFAULT_CELL_HEIGHT = 40;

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
    DropdownComponent,
    HomeChartComponent,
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
  public pools$!: Observable<SelectOption<PoolLabel>[]>;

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

  @ViewChild('homeChart')
  private homeChart?: HomeChartComponent;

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

  private pageDefaultTitle: string = '';

  // Performance optimization cache properties
  public sparklineAsicRows: SparklineAsicRow[] = [];
  public sparklineViewBox: string = '0 0 100 30';
  public efficiency: number = 0;
  public efficiencyAverage: number = 0;
  public expectedEfficiency: number = 0;
  public activePoolShareWarning: boolean = true;
  public orderedCoinbaseOutputs: ISystemInfo['coinbaseOutputs'] = [];
  public sortedRejectionReasons: Array<{ message: string; count: number; percentage: number }> = [];
  public networkDifficultyPercentage: string = '0';
  public payoutPercentage: number = -1;

  private destroy$ = new Subject<void>();
  private latestInfo?: ISystemInfo;
  private resizeTimer: any;

  private staleCheckInterval: any;
  private lastMessageTime: number = 0;

  @Input() uri = '';

  constructor(
    private systemService: SystemApiService,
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
    effect(() => {
      // Refresh grid when wide view toggles
      if (this.layoutService.isWideView() !== undefined) {
        setTimeout(() => {
          this.grid?.compact();
          this.homeChart?.resize();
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

    this.pageDefaultTitle = this.titleService.getTitle();
    this.loadingService.loading$.next(true);

    this.ngZone.runOutsideAngular(() => {
      this.staleCheckInterval = setInterval(() => this.checkStaleData(), 1000);
    });

    this.startGetLiveData();
  }

  @HostListener('document:visibilitychange')
  @HostListener('window:focus')
  public onVisibilityChange() {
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
    }
  }

  @HostListener('window:resize')
  onWindowResize() {
    clearTimeout(this.resizeTimer);
    this.resizeTimer = setTimeout(() => {
      this.homeChart?.resize();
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

    setTimeout(() => this.homeChart?.resize(), 100);

    this.grid.on('change', () => {
      this.saveLayout();
    });

    this.grid.on('resizestop', (_event: Event, el: GridItemHTMLElement) => {
      if (el.gridstackNode?.id === 'chart') {
        const isMobile = window.innerWidth < 768;
        if (!isMobile && el.gridstackNode.h) {
           el.dataset['desktopH'] = String(el.gridstackNode.h);
        }
        setTimeout(() => this.homeChart?.resize(), 100);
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

        this.updateDomainSparklines(info);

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
}
