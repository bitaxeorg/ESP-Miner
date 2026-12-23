import { ChangeDetectionStrategy, ChangeDetectorRef, Component, HostListener, OnDestroy, OnInit, ViewChild } from '@angular/core';
import { FormBuilder, FormGroup, ReactiveFormsModule } from '@angular/forms';
import { map, Subject, Subscription, takeUntil } from 'rxjs';
import { AppChartComponent } from 'src/app/components/chart/app-chart.component';
import { DropdownComponent } from 'src/app/components/dropdown/dropdown.component';
import { SystemInfo as ISystemInfo } from 'src/app/generated/models';
import { LocalStorageService } from 'src/app/local-storage.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { SystemApiService } from 'src/app/services/system.service';
import { ThemeService } from 'src/app/services/theme.service';
import {
  ChartUnitGroups,
  formatChartMetricValue,
  getChartMetricDivisor,
  getChartMetricLabel,
  getChartMetricMin,
  getChartMetricSuggestedMax,
  getChartMetricValue
} from './chart-metrics';

const HOME_CHART_DATA_SOURCES = 'HOME_CHART_DATA_SOURCES';
const HOME_CHART_HIDDEN_SENSORS = 'HOME_CHART_HIDDEN_SENSORS';
const DEFAULT_HIDDEN_SENSORS = new Set(['hashrate_1m', 'hashrate_10m', 'hashrate_1h', 'vrTemp', 'none']);

const ADAPTIVE_TICK_INTERVALS = [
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

@Component({
  selector: 'app-home-chart',
  templateUrl: './home-chart.component.html',
  styleUrls: ['./home-chart.component.scss'],
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [ReactiveFormsModule, DropdownComponent, AppChartComponent]
})
export class HomeChartComponent implements OnInit, OnDestroy {
  @ViewChild('chart')
  private chart?: AppChartComponent;

  public form!: FormGroup;
  public chartOptions: any;
  public dataLabel: number[] = [];
  public chartDatasets: { [key: string]: (number | null)[] } = {};
  public chartUnitGroups = ChartUnitGroups;
  public chartHiddenSensors: Record<string, boolean> = {};
  public chartData?: any;

  private currentInterval = ADAPTIVE_TICK_INTERVALS[0];
  private chartWidth = 800;
  private lastChartUpdate = 0;
  private lastBucket = -1;
  private maxPower = 0;
  private maxTemp = 75;
  private statsLimit = 720;

  private lastHasVrTemp = false;
  private lastHasAsicTemp2 = false;
  private lastHasFanRpm = false;
  private lastHasFan2Rpm = false;
  private sensorGroupsInitialized = false;

  private lastSharesAcceptedCount = -1;
  private lastSharesRejectedCount = -1;

  private isStatsLoaded = false;
  private lastStatsFrequency = 30;
  private lastHiddenTime = 0;
  private latestInfo?: ISystemInfo;

  private destroy$ = new Subject<void>();
  private statsSubscription?: Subscription;

  constructor(
    private fb: FormBuilder,
    private systemService: SystemApiService,
    private liveDataService: LiveDataService,
    private themeService: ThemeService,
    private storageService: LocalStorageService,
    private cd: ChangeDetectorRef
  ) {
    this.initializeChart();
  }

  ngOnInit(): void {
    this.themeService.getThemeSettings()
      .pipe(takeUntil(this.destroy$))
      .subscribe(() => {
        this.updateChartColors();
      });

    const dataSources = this.storageService.getItem(HOME_CHART_DATA_SOURCES);
    const parsedConfig: { chartY1Unit: string; chartY2Unit: string } = {
      chartY1Unit: 'hashrate',
      chartY2Unit: 'temperature'
    };

    if (dataSources !== null) {
      try {
        const stored = JSON.parse(dataSources);
        // Migration from old strings
        if (stored.chartY1Data) parsedConfig.chartY1Unit = 'hashrate';
        if (stored.chartY2Data) parsedConfig.chartY2Unit = 'temperature';
        if (stored.chartY1Unit) parsedConfig.chartY1Unit = stored.chartY1Unit;
        if (stored.chartY2Unit) parsedConfig.chartY2Unit = stored.chartY2Unit;
      } catch (e) {}
    }

    const hiddenSensors = this.storageService.getItem(HOME_CHART_HIDDEN_SENSORS);
    if (hiddenSensors !== null) {
      try {
        this.chartHiddenSensors = JSON.parse(hiddenSensors);
      } catch (e) {}
    }

    this.form = this.fb.group(parsedConfig);

    this.form.valueChanges
      .pipe(takeUntil(this.destroy$))
      .subscribe(() => {
        this.storageService.setItem(HOME_CHART_DATA_SOURCES, JSON.stringify(this.form.getRawValue()));
        this.loadPreviousData();
      });

    this.loadPreviousData();
    this.subscribeLiveData();
  }

  ngOnDestroy(): void {
    this.statsSubscription?.unsubscribe();
    this.destroy$.next();
    this.destroy$.complete();
  }

  public resize(): void {
    this.chart?.chart?.resize();
  }

  @HostListener('document:visibilitychange')
  @HostListener('window:focus')
  public onVisibilityChange(): void {
    if (document.visibilityState === 'hidden') {
      if (!this.lastHiddenTime) {
        this.lastHiddenTime = Date.now();
      }
      return;
    }

    if (document.visibilityState === 'visible') {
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

  private subscribeLiveData(): void {
    this.liveDataService.info$
      .pipe(
        map(info => ({
          ...info,
          voltage: info.voltage / 1000,
          current: info.current / 1000,
          coreVoltageActual: info.coreVoltageActual / 1000,
          coreVoltage: info.coreVoltage / 1000
        })),
        takeUntil(this.destroy$)
      )
      .subscribe(info => {
        this.latestInfo = info;
        this.maxPower = Math.max(info.maxPower || 0, info.power || 0);
        this.maxTemp = Math.max(75, info.temp || 0, info.temp2 || 0, info.temptarget || 0);
        this.statsLimit = info.statsLimit || 720;

        this.updateSupportedSensors(info);

        const now = Date.now();
        if (!info.power_fault && this.isStatsLoaded && (now - this.lastChartUpdate >= 1000)) {
          this.lastChartUpdate = now;

          const y1Unit = this.form.get('chartY1Unit')?.value;
          const y2Unit = this.form.get('chartY2Unit')?.value;
          const y1Labels = ChartUnitGroups.find(g => g.value === y1Unit)?.labels || [];
          const y2Labels = ChartUnitGroups.find(g => g.value === y2Unit)?.labels || [];

          this.dataLabel.push(now);

          const hasNewShare =
            (this.lastSharesAcceptedCount !== -1 && info.sharesAccepted > this.lastSharesAcceptedCount) ||
            (this.lastSharesRejectedCount !== -1 && info.sharesRejected > this.lastSharesRejectedCount);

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
            } else {
              val = getChartMetricValue(labelKey, info);
            }
            this.chartDatasets[labelKey].push(val);
          });

          this.limitDataPoints(info.statsFrequency);

          if (document.visibilityState !== 'hidden') {
            this.updateChart(info);
          }

          this.lastSharesAcceptedCount = info.sharesAccepted;
          this.lastSharesRejectedCount = info.sharesRejected;
        } else if (this.lastSharesAcceptedCount === -1) {
          this.lastSharesAcceptedCount = info.sharesAccepted;
          this.lastSharesRejectedCount = info.sharesRejected;
        }

        this.cd.markForCheck();
      });
  }

  private isSensorSupported(labelKey: string, info?: ISystemInfo): boolean {
    switch (labelKey) {
      case 'vrTemp': return info ? (this.lastHasVrTemp || !!info.vrTemp) : this.lastHasVrTemp;
      case 'asicTemp2': return info ? (this.lastHasAsicTemp2 || !!(info.temp2 && info.temp2 !== -1)) : this.lastHasAsicTemp2;
      case 'fanRpm': return info ? (this.lastHasFanRpm || !!info.fanrpm) : this.lastHasFanRpm;
      case 'fan2Rpm': return info ? (this.lastHasFan2Rpm || !!info.fan2rpm) : this.lastHasFan2Rpm;
      default: return true;
    }
  }

  private updateSupportedSensors(info: ISystemInfo): void {
    const hasVrTemp = this.isSensorSupported('vrTemp', info);
    const hasAsicTemp2 = this.isSensorSupported('asicTemp2', info);
    const hasFanRpm = this.isSensorSupported('fanRpm', info);
    const hasFan2Rpm = this.isSensorSupported('fan2Rpm', info);

    if (
      !this.sensorGroupsInitialized ||
      this.lastHasVrTemp !== hasVrTemp ||
      this.lastHasAsicTemp2 !== hasAsicTemp2 ||
      this.lastHasFanRpm !== hasFanRpm ||
      this.lastHasFan2Rpm !== hasFan2Rpm
    ) {
      this.sensorGroupsInitialized = true;
      this.lastHasVrTemp = hasVrTemp;
      this.lastHasAsicTemp2 = hasAsicTemp2;
      this.lastHasFanRpm = hasFanRpm;
      this.lastHasFan2Rpm = hasFan2Rpm;

      this.chartUnitGroups = ChartUnitGroups.map(group => ({
        ...group,
        labels: group.labels.filter(label => this.isSensorSupported(label))
      })).filter(group => group.labels.length > 0 || group.value === 'none');

      this.rebuildChartDatasets();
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
        const label = getChartMetricLabel(labelKey);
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

  private refreshChartFill(): void {
    const onFilledAxis = (this.chartData?.datasets ?? []).filter((dataset: any) => dataset.yAxisID === 'y');
    const target = onFilledAxis.find((dataset: any) => !dataset.hidden && dataset.showLine !== false);
    onFilledAxis.forEach((dataset: any) => {
      dataset.fill = (dataset === target && dataset.showLine !== false);
    });
  }

  private rebuildChartDatasets(): void {
    const datasets = [
      ...this.createChartDatasets('y'),
      ...this.createChartDatasets('y2')
    ];

    if (this.chartData) {
      this.chartData = {
        ...this.chartData,
        labels: this.dataLabel,
        datasets
      };
    }
  }

  private updateChartColors(): void {
    const documentStyle = getComputedStyle(document.documentElement);
    const textColorSecondary = documentStyle.getPropertyValue('--color-text-secondary').trim();
    const surfaceBorder = documentStyle.getPropertyValue('--color-border-content').trim();
    const primaryColor = documentStyle.getPropertyValue('--color-primary').trim();
    const axis2Color = documentStyle.getPropertyValue('--chart-axis2-color').trim() || textColorSecondary;

    this.rebuildChartDatasets();

    if (this.chartOptions) {
      this.chartOptions.scales.x.ticks.color = textColorSecondary;
      this.chartOptions.scales.x.grid.color = surfaceBorder;
      this.chartOptions.scales.y.ticks.color = primaryColor;
      this.chartOptions.scales.y.grid.color = surfaceBorder;
      this.chartOptions.scales.y2.ticks.color = axis2Color;
      this.chartOptions.scales.y2.grid.color = surfaceBorder;
    }

    this.chartOptions = { ...this.chartOptions };
    this.chartData = { ...this.chartData };
    this.chart?.chart?.update();
    this.cd.markForCheck();
  }

  private initializeChart(): void {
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
          onClick: (_e: any, legendItem: any, legend: any) => {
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
            label: (tooltipItem: any) => {
              const label = tooltipItem.dataset.label || '';
              if (label) {
                return `${label}: ${formatChartMetricValue(tooltipItem.raw, label)}`;
              }
              return tooltipItem.raw;
            }
          }
        }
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
              hour: 'HH:mm'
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
              return y1Dataset?.label ? formatChartMetricValue(value, y1Dataset.label, { tickmark: true }) : value.toString();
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
              return y2Dataset?.label ? formatChartMetricValue(value, y2Dataset.label, { tickmark: true }) : value.toString();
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

  private loadPreviousData(clear: boolean = true): void {
    this.isStatsLoaded = false;
    const y1Unit = this.form.get('chartY1Unit')?.value;
    const y2Unit = this.form.get('chartY2Unit')?.value;
    const y1Labels = ChartUnitGroups.find(g => g.value === y1Unit)?.labels || [];
    const y2Labels = ChartUnitGroups.find(g => g.value === y2Unit)?.labels || [];
    const allLabels = Array.from(new Set([...y1Labels, ...y2Labels]));

    this.statsSubscription?.unsubscribe();
    this.statsSubscription = this.systemService.getStatistics(y1Labels, y2Labels)
      .pipe(takeUntil(this.destroy$))
      .subscribe({
        next: stats => {
          const idxTimestamp = stats.labels.indexOf('timestamp');

          stats.labels.forEach((labelKey, labelIdx) => {
            const divisor = getChartMetricDivisor(labelKey);
            if (divisor) {
              stats.statistics.forEach((element: (number | null)[]) => {
                if (element[labelIdx] !== undefined && element[labelIdx] !== null) {
                  element[labelIdx] = element[labelIdx] / divisor;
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

          const existingPoints = clear ? [] : this.dataLabel.map((timestamp, i) => {
            const values: Record<string, number | null> = {};
            allLabels.forEach(labelKey => {
              values[labelKey] = this.chartDatasets[labelKey]?.[i] ?? null;
            });
            return { timestamp, values };
          }).sort((a, b) => a.timestamp - b.timestamp);

          const backendPoints = stats.statistics.map((element: (number | null)[]) => {
            const values: Record<string, number | null> = {};
            allLabels.forEach(labelKey => {
              const labelIdx = stats.labels.indexOf(labelKey);
              values[labelKey] = labelIdx !== -1 ? element[labelIdx] : null;
            });
            return {
              timestamp: Date.now() - stats.currentTimestamp + (element[idxTimestamp] ?? 0),
              values
            };
          }).sort((a, b) => a.timestamp - b.timestamp);

          const pointsToInsert = existingPoints.length === 0
            ? backendPoints
            : existingPoints.map((p, i) => ({
                start: p.timestamp,
                end: i < existingPoints.length - 1 ? existingPoints[i + 1].timestamp : Date.now()
              })).flatMap(interval => {
                const points = backendPoints.filter(bp => bp.timestamp > interval.start && bp.timestamp < interval.end);
                return points.length >= 3 ? points : [];
              });

          if (clear || pointsToInsert.length > 0) {
            const mergedPoints = clear
              ? backendPoints
              : [...existingPoints, ...pointsToInsert].sort((a, b) => a.timestamp - b.timestamp);

            this.clearDataPoints();
            mergedPoints.forEach(p => {
              this.dataLabel.push(p.timestamp);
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
          this.cd.markForCheck();
        },
        error: () => {
          if (clear) {
            this.clearDataPoints();
          } else {
            this.rebuildChartDatasets();
          }
          this.updateChart(undefined, true);
          this.isStatsLoaded = true;
          this.cd.markForCheck();
        }
      });
  }

  public clearDataPoints(): void {
    this.isStatsLoaded = false;
    this.dataLabel.length = 0;
    this.chartDatasets = {};
    const y1Unit = this.form.get('chartY1Unit')?.value;
    const y2Unit = this.form.get('chartY2Unit')?.value;
    const y1Labels = ChartUnitGroups.find(g => g.value === y1Unit)?.labels || [];
    const y2Labels = ChartUnitGroups.find(g => g.value === y2Unit)?.labels || [];
    for (const label of y1Labels) this.chartDatasets[label] = [];
    for (const label of y2Labels) this.chartDatasets[label] = [];
    this.rebuildChartDatasets();
  }

  private updateChart(info?: ISystemInfo, forceScaleUpdate: boolean = false): void {
    const y1Unit = this.form.get('chartY1Unit')?.value;
    const y2Unit = this.form.get('chartY2Unit')?.value;
    const y1Labels = ChartUnitGroups.find(g => g.value === y1Unit)?.labels || [];
    const y2Labels = ChartUnitGroups.find(g => g.value === y2Unit)?.labels || [];

    this.chartOptions.scales.y.display = (y1Unit !== 'none');
    this.chartOptions.scales.y2.display = (y2Unit !== 'none');

    const currentInfo = info || this.latestInfo;
    if (currentInfo) {
      const statsFrequency = currentInfo.statsFrequency || 0;
      const currentBucket = statsFrequency > 0
        ? Math.floor(currentInfo.uptimeSeconds / statsFrequency)
        : currentInfo.uptimeSeconds;

      if (forceScaleUpdate || currentBucket !== this.lastBucket) {
        this.chartOptions.scales.y.suggestedMin = undefined;
        this.chartOptions.scales.y2.suggestedMin = undefined;

        const y1Label = y1Labels.length > 0 ? y1Labels[0] : 'none';
        const y2Label = y2Labels.length > 0 ? y2Labels[0] : 'none';
        const bounds = { maxPower: this.maxPower, maxTemp: this.maxTemp };

        this.chartOptions.scales.y.min = getChartMetricMin(y1Label);
        this.chartOptions.scales.y2.min = getChartMetricMin(y2Label);

        this.chartOptions.scales.y.suggestedMax = getChartMetricSuggestedMax(y1Label, currentInfo, bounds);
        this.chartOptions.scales.y2.suggestedMax = getChartMetricSuggestedMax(y2Label, currentInfo, bounds);

        this.lastBucket = currentBucket;
      }
    }

    this.updateAdaptiveTicks();
    this.chartData = { ...this.chartData };
    this.chart?.refresh();
  }

  public limitDataPoints(statsFrequency: number = 0): void {
    const limit = this.statsLimit;
    if (this.dataLabel.length <= limit) return;

    const statsFrequencyMs = (statsFrequency || 30) * 1000;
    const windowDurationMs = limit * statsFrequencyMs;

    const currentSpan = this.dataLabel[this.dataLabel.length - 1] - this.dataLabel[0];
    if (currentSpan >= windowDurationMs) {
      const excess = this.dataLabel.length - limit;
      if (excess > 0) {
        this.dataLabel.splice(0, excess);
        Object.keys(this.chartDatasets).forEach(k => {
          this.chartDatasets[k].splice(0, excess);
        });
      }
    }

    while (this.dataLabel.length > limit) {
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
      const removedMin = rMin?.[low];
      const removedMax = rMax?.[low];

      this.dataLabel.splice(low, 1);
      Object.keys(this.chartDatasets).forEach(k => {
        this.chartDatasets[k].splice(low, 1);
      });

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
    }

    if (this.chartData && document.visibilityState !== 'hidden') {
      this.chartData = { ...this.chartData };
    }
  }

  public updateAdaptiveTicks(): void {
    if (this.dataLabel.length < 2) return;

    const totalSpanMs = this.dataLabel[this.dataLabel.length - 1] - this.dataLabel[0];
    const maxTicks = Math.min(16, Math.max(3, Math.floor(this.chartWidth / 80)));

    this.currentInterval =
      ADAPTIVE_TICK_INTERVALS.find(i => totalSpanMs / i.ms < maxTicks + 1) ||
      ADAPTIVE_TICK_INTERVALS[ADAPTIVE_TICK_INTERVALS.length - 1];

    const xAxis = (this.chartOptions.scales as any).x;
    if (xAxis.time.unit !== this.currentInterval.unit || xAxis.time.stepSize !== this.currentInterval.step) {
      xAxis.time.unit = this.currentInterval.unit;
      xAxis.time.stepSize = this.currentInterval.step;
    }
  }
}
