import { Component, ElementRef, Input, ViewChild, OnInit, OnDestroy, ChangeDetectorRef } from '@angular/core';
import { EMPTY, Observable, Subject, switchMap, takeUntil } from 'rxjs';
import { ToastrService, ActiveToast } from 'ngx-toastr';
import { SystemApiService } from 'src/app/services/system.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { LayoutService } from './service/app.layout.service';
import { SensitiveData } from 'src/app/services/sensitive-data.service';
import { DashboardEditService } from 'src/app/services/dashboard-edit.service';
import { AuthService } from 'src/app/services/auth.service';
import { SystemInfo as ISystemInfo } from 'src/app/generated/models';
import { RouterLink } from '@angular/router';
import { AsyncPipe } from '@angular/common';
import { TooltipDirective } from '../directives/tooltip.directive';
import { WifiIconComponent } from '../components/wifi-icon/wifi-icon.component';
import { CheckboxComponent } from '../components/checkbox/checkbox.component';
import { FormsModule } from '@angular/forms';
import { RestartConfirmationService } from '../services/restart-confirmation.service';

@Component({
  selector: 'app-topbar',
  templateUrl: './app.topbar.component.html',
  imports: [RouterLink, TooltipDirective, WifiIconComponent, CheckboxComponent, FormsModule, AsyncPipe]
})
export class AppTopBarComponent implements OnInit, OnDestroy {
  private destroy$ = new Subject<void>();
  private otaToastRef: ActiveToast<any> | null = null;
  private wasOtaUpdating = false;

  public info$: Observable<ISystemInfo>;
  public sensitiveDataHidden: boolean = false;
  public isMiningPaused: boolean = false;
  public isAuthenticated: boolean = false;
  public isWidgetPanelOpen = false;

  @Input() isAPMode: boolean = false;

  @ViewChild('menubutton') menuButton!: ElementRef;

  constructor(
    public layoutService: LayoutService,
    private systemService: SystemApiService,
    private liveDataService: LiveDataService,
    private authService: AuthService,
    private toastr: ToastrService,
    private sensitiveData: SensitiveData,
    private restartConfirmation: RestartConfirmationService,
    public dashboardEdit: DashboardEditService,
    private cdr: ChangeDetectorRef,
  ) {
    this.info$ = this.liveDataService.info$;
  }

  ngOnInit() {
    const host = window.location.host;
    this.isAuthenticated = !!this.authService.getCredentials(host);
    this.authService.credentialsChanged$
      .pipe(takeUntil(this.destroy$))
      .subscribe((changedHost: string) => {
        if (changedHost === host) {
          this.isAuthenticated = !!this.authService.getCredentials(host);
        }
      });

    this.sensitiveData.hidden
      .pipe(takeUntil(this.destroy$))
      .subscribe((hidden: boolean) => {
        this.sensitiveDataHidden = hidden;
      });

    this.info$.pipe(takeUntil(this.destroy$)).subscribe((info: ISystemInfo) => {
      if ((info as any).miningPaused !== undefined) {
        this.isMiningPaused = (info as any).miningPaused;
      }

      if (info.isFirmwareUpdate === 1) {
        this.wasOtaUpdating = true;
        const percent = info.firmwareUpdatePercent ?? 0;
        const status = info.firmwareUpdateStatus || 'Updating...';
        const title = 'Firmware Update';

        if (!this.otaToastRef) {
          this.otaToastRef = this.toastr.info(status, title, {
            disableTimeOut: true,
            tapToDismiss: false,
            closeButton: false,
            progressBar: true,
          });
        }
        this.updateOtaToast(title, status, percent);
      } else if (this.otaToastRef) {
        this.toastr.clear(this.otaToastRef.toastId);
        this.otaToastRef = null;
        if (this.wasOtaUpdating) {
          this.wasOtaUpdating = false;
          const status = info.firmwareUpdateStatus;
          if (status && status !== 'Rebooting...') {
            this.toastr.error(status, 'Firmware Update Failed');
          } else {
            this.toastr.success('Firmware update completed!');
          }
        }
      }
    });

    this.liveDataService.connected$.pipe(takeUntil(this.destroy$)).subscribe((connected: boolean) => {
      if (!connected && this.otaToastRef) {
        this.updateOtaToast('Firmware Update', 'Device is rebooting...', 100);
      }
    });
  }

  private updateOtaToast(title: string, message: string, percent: number) {
    if (!this.otaToastRef) {
      return;
    }
    const inst = this.otaToastRef.toastRef?.componentInstance;
    if (inst) {
      inst.title = title;
      inst.message = message;
      if (inst.toastPackage) {
        inst.toastPackage.title = title;
        inst.toastPackage.message = message;
      }
      if (typeof inst.width?.set === 'function') {
        inst.width.set(percent);
      }
    }
    if (this.otaToastRef.portal?.changeDetectorRef) {
      this.otaToastRef.portal.changeDetectorRef.markForCheck();
      this.otaToastRef.portal.changeDetectorRef.detectChanges();
    }
    this.cdr.detectChanges();
  }

  ngOnDestroy() {
    if (this.otaToastRef) {
      this.toastr.clear(this.otaToastRef.toastId);
      this.otaToastRef = null;
    }

    this.destroy$.next();
    this.destroy$.complete();
  }

  public toggleSensitiveData() {
    this.sensitiveData.toggle();
  }

  public toggleMiningPaused() {
    const action = this.isMiningPaused
      ? this.systemService.resumeMining()
      : this.systemService.pauseMining();
    const newPausedState = !this.isMiningPaused;
    action.subscribe({
      next: (response) => {
        this.isMiningPaused = newPausedState;
        this.toastr.success(response.message);
      },
      error: () => this.toastr.error('Failed to change mining state')
    });
  }

  public restart() {
    if (this.restartConfirmation.confirmRestart()) {
      this.systemService.restart().subscribe({
        next: () => this.toastr.success('Device restarted'),
        error: () => this.toastr.error('Restart failed')
      });
    }
  }

  public isUnlocked(info: ISystemInfo): boolean {
    return this.isAuthenticated || info.authReadRequired === 1;
  }

  public toggleAuth(info: ISystemInfo) {
    const host = window.location.host;
    if (this.isUnlocked(info)) {
      this.authService.clearCredentials(host);
      if (info.authReadRequired === 1) {
        const xhr = new XMLHttpRequest();
        xhr.open('GET', '/', true, 'logout', 'logout');
        xhr.onloadend = () => window.location.reload();
        xhr.send();
      } else {
        this.toastr.info('Session locked');
      }
    } else {
      this.authService.prompt(host).pipe(
        switchMap((token) => token ? this.systemService.updateSystem('', {}) : EMPTY)
      ).subscribe({
        next: () => this.toastr.success('Unlocked'),
        error: (err) => {
          if (err?.status !== 401) {
            this.toastr.error('Authentication check failed');
          }
        }
      });
    }
  }
}
