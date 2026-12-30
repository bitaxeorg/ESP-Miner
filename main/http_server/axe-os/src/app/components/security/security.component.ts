import { Component, OnDestroy, OnInit } from '@angular/core';
import { AbstractControl, FormBuilder, FormControl, FormGroup, FormsModule, ReactiveFormsModule, ValidationErrors } from '@angular/forms';
import { HttpErrorResponse } from '@angular/common/http';
import { AsyncPipe } from '@angular/common';
import { Observable, Subject } from 'rxjs';
import { takeUntil } from 'rxjs/operators';
import { ToastrService } from 'ngx-toastr';
import { SystemInfo } from 'src/app/generated/models';
import { AuthService } from 'src/app/services/auth.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { LoadingService } from 'src/app/services/loading.service';
import { SystemApiService } from 'src/app/services/system.service';
import { getHttpErrorMessage } from 'src/app/utils/error-handler';
import { CheckboxComponent } from '../checkbox/checkbox.component';
import { TooltipTextIconComponent } from '../tooltip-text-icon/tooltip-text-icon.component';

@Component({
  selector: 'app-security',
  templateUrl: './security.component.html',
  imports: [AsyncPipe, FormsModule, ReactiveFormsModule, CheckboxComponent, TooltipTextIconComponent]
})
export class SecurityComponent implements OnInit, OnDestroy {
  public info$: Observable<SystemInfo>;
  public form!: FormGroup;
  public authEnabled = false;
  public showAxeosPassword = false;

  public otaLocked = true;
  public otaButtonRequiredControl = new FormControl(true, { nonNullable: true });
  public savingOtaProtection = false;

  public pinPending = false;
  public pinActive = false;
  public pinInput = '';
  public requestingPin = false;
  public submittingPin = false;
  public displayActive = false;
  public physicalUnlockRemaining = 0;

  private destroy$ = new Subject<void>();
  private formInitialized = false;
  private pendingOtaButtonRequired: boolean | null = null;
  private pinStatusEpoch = 0;
  private pinStatusSeq = 0;
  private pinStatusAppliedSeq = 0;
  private pinPendingTimer: ReturnType<typeof setTimeout> | null = null;

  constructor(
    private fb: FormBuilder,
    private systemService: SystemApiService,
    private liveDataService: LiveDataService,
    private authService: AuthService,
    private loadingService: LoadingService,
    private toastr: ToastrService
  ) {
    this.info$ = this.liveDataService.info$;
  }

  public ngOnInit(): void {
    this.refreshPinStatus();

    this.liveDataService.info$
      .pipe(takeUntil(this.destroy$))
      .subscribe(info => {
        if (!this.formInitialized) {
          this.initPasswordForm(info);
          this.formInitialized = true;
        }

        const buttonRequired = info.otaButtonRequired !== 0;
        this.physicalUnlockRemaining = info.otaUnlockRemaining || 0;
        if (buttonRequired === this.pendingOtaButtonRequired) {
          this.pendingOtaButtonRequired = null;
        }
        if (this.pendingOtaButtonRequired === null) {
          this.otaLocked = buttonRequired && !(info.otaUnlockRemaining > 0);
          if (info.otaUnlockRemaining > 0) {
            this.pinPending = false;
            this.pinActive = false;
            this.pinInput = '';
            this.clearPinPendingTimer();
          }
          if (!this.savingOtaProtection) {
            this.otaButtonRequiredControl.setValue(buttonRequired);
            if (this.otaLocked) {
              this.otaButtonRequiredControl.disable();
            } else {
              this.otaButtonRequiredControl.enable();
            }
          }
        }
      });

    this.liveDataService.connected$
      .pipe(takeUntil(this.destroy$))
      .subscribe(connected => {
        if (connected) {
          this.refreshPinStatus();
        }
      });
  }

  public ngOnDestroy(): void {
    this.clearPinPendingTimer();
    this.destroy$.next();
    this.destroy$.complete();
  }

  private initPasswordForm(info: SystemInfo): void {
    this.authEnabled = info.authEnabled === 1;
    this.form = this.fb.group({
      axeosPassword: [this.authEnabled ? '*****' : '', [this.axeosPasswordValidator]],
      authReadRequired: [{ value: this.authEnabled && info.authReadRequired === 1, disabled: !this.authEnabled }]
    });
    this.form.get('axeosPassword')?.valueChanges
      .pipe(takeUntil(this.destroy$))
      .subscribe((value: string | null) => {
        const readControl = this.form.get('authReadRequired');
        if (!readControl) return;
        const hasPassword = (value ?? '').length > 0;
        if (hasPassword) {
          if (readControl.disabled) {
            readControl.enable({ emitEvent: false });
          }
        } else if (readControl.enabled) {
          readControl.disable({ emitEvent: false });
        }
      });
  }

  private axeosPasswordValidator = (control: AbstractControl): ValidationErrors | null => {
    const value: string = control.value ?? '';
    if (control.dirty && value === '*****') {
      return { reservedPlaceholder: true };
    }
    const byteLength = new TextEncoder().encode(value).length;
    if (byteLength > 64) {
      return { maxBytes: { max: 64, actual: byteLength } };
    }
    return null;
  };

  public toggleAxeosPasswordVisibility(): void {
    this.showAxeosPassword = !this.showAxeosPassword;
  }

  public savePasswordSettings(): void {
    const raw = this.form.getRawValue();
    const payload: Record<string, any> = {
      authReadRequired: raw.authReadRequired
    };

    const passwordValue = raw.axeosPassword == null ? '' : raw.axeosPassword;
    let submittedPassword: string | undefined;
    if (this.form.controls['axeosPassword']?.dirty && passwordValue !== '*****') {
      payload['axeosPassword'] = passwordValue;
      submittedPassword = passwordValue;
      if (submittedPassword === '') {
        payload['authReadRequired'] = false;
      }
    }

    this.systemService.updateSystem('', payload)
      .pipe(this.loadingService.lockUIUntilComplete())
      .subscribe({
        next: () => {
          const targetHost = this.authService.getHostFromUrl('');
          if (submittedPassword !== undefined) {
            if (submittedPassword.length > 0) {
              this.authEnabled = true;
              this.authService.setCredentials(targetHost, this.authService.encodeBasicToken(submittedPassword));
              const passControl = this.form.get('axeosPassword');
              passControl?.markAsPristine();
              passControl?.setValue('*****', { emitEvent: false });
              passControl?.updateValueAndValidity({ emitEvent: false });
            } else {
              this.authEnabled = false;
              this.authService.clearCredentials(targetHost);
              this.form.get('authReadRequired')?.setValue(false, { emitEvent: false });
            }
            this.showAxeosPassword = false;
          }
          this.form.markAsPristine();
          this.toastr.success('Security settings saved.');
        },
        error: (err: HttpErrorResponse) => {
          this.toastr.error(`Could not save security settings. ${getHttpErrorMessage(err)}`);
        }
      });
  }

  public toggleOtaButtonRequired(checked: boolean): void {
    this.pendingOtaButtonRequired = null;
    this.savingOtaProtection = true;
    this.otaButtonRequiredControl.disable();
    this.systemService.updateSystem('', { otaButtonRequired: checked ? 1 : 0 }).subscribe({
      next: () => {
        this.savingOtaProtection = false;
        this.pendingOtaButtonRequired = checked;
        this.otaLocked = checked;
        if (checked) {
          this.physicalUnlockRemaining = 0;
        } else {
          this.otaButtonRequiredControl.enable();
        }
        this.toastr.success(checked ? 'Physical update protection enabled.' : 'Physical update protection disabled. Remote updates are allowed.');
      },
      error: (err) => {
        this.savingOtaProtection = false;
        this.otaButtonRequiredControl.setValue(!checked);
        if (!this.otaLocked) {
          this.otaButtonRequiredControl.enable();
        }
        this.toastr.error(`Failed to change update protection. ${getHttpErrorMessage(err)}`);
      }
    });
  }

  private clearPinPendingTimer(): void {
    if (this.pinPendingTimer !== null) {
      clearTimeout(this.pinPendingTimer);
      this.pinPendingTimer = null;
    }
  }

  private schedulePinPendingRefresh(remainingSeconds: number): void {
    this.clearPinPendingTimer();
    if (remainingSeconds <= 0) {
      return;
    }
    this.pinPendingTimer = setTimeout(() => {
      this.pinPendingTimer = null;
      this.refreshPinStatus();
    }, remainingSeconds * 1000);
  }

  public refreshPinStatus(): void {
    const epoch = this.pinStatusEpoch;
    const seq = ++this.pinStatusSeq;
    this.systemService.getSecurityPinStatus().pipe(takeUntil(this.destroy$)).subscribe({
      next: (status) => {
        if (epoch !== this.pinStatusEpoch || seq <= this.pinStatusAppliedSeq) {
          return;
        }
        this.pinStatusAppliedSeq = seq;
        this.pinPending = status.pending;
        this.pinActive = status.active;
        this.displayActive = status.displayActive;
        if (status.unlocked) {
          this.physicalUnlockRemaining = status.unlockRemaining;
          this.otaLocked = false;
          if (!this.savingOtaProtection) {
            this.otaButtonRequiredControl.enable();
          }
        }
        if (status.pending) {
          this.schedulePinPendingRefresh(status.pendingRemaining);
        } else if (status.active) {
          this.schedulePinPendingRefresh(status.activeRemaining);
        } else {
          this.clearPinPendingTimer();
        }
        if (!status.active) {
          this.pinInput = '';
        }
      },
      error: () => {
        if (epoch !== this.pinStatusEpoch || seq !== this.pinStatusSeq) {
          return;
        }
        if (this.pinPending) {
          this.pinPending = false;
          this.clearPinPendingTimer();
        } else if (this.pinActive) {
          this.schedulePinPendingRefresh(5);
        }
      }
    });
  }

  public requestPin(): void {
    const epoch = ++this.pinStatusEpoch;
    this.requestingPin = true;
    this.systemService.requestSecurityPin().pipe(takeUntil(this.destroy$)).subscribe({
      next: (res) => {
        if (epoch !== this.pinStatusEpoch) {
          return;
        }
        this.pinStatusEpoch++;
        this.requestingPin = false;
        this.pinPending = res.pending;
        if (res.pending) {
          this.schedulePinPendingRefresh(res.pendingRemaining);
        } else {
          this.clearPinPendingTimer();
        }
        this.toastr.info(res.message);
      },
      error: (err) => {
        this.requestingPin = false;
        this.toastr.error(getHttpErrorMessage(err));
        this.refreshPinStatus();
      }
    });
  }

  public submitPin(): void {
    const pin = this.pinInput.trim();
    if (!/^\d{6}$/.test(pin)) {
      return;
    }
    this.pinStatusEpoch++;
    this.submittingPin = true;
    this.systemService.unlockWithSecurityPin(pin).pipe(takeUntil(this.destroy$)).subscribe({
      next: (res) => {
        this.submittingPin = false;
        this.pinActive = false;
        this.pinPending = false;
        this.pinInput = '';
        this.clearPinPendingTimer();
        this.otaLocked = false;
        this.physicalUnlockRemaining = res.otaUnlockRemaining;
        if (!this.savingOtaProtection) {
          this.otaButtonRequiredControl.enable();
        }
        this.toastr.success('Device physically unlocked for 120 seconds.');
      },
      error: (err) => {
        this.submittingPin = false;
        this.pinInput = '';
        this.toastr.error(getHttpErrorMessage(err));
        if (err instanceof HttpErrorResponse && (err.status === 409 || err.error?.attemptsLeft === 0)) {
          this.pinActive = false;
        }
        this.refreshPinStatus();
      }
    });
  }
}
