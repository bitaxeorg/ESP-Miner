import { Component, ViewChild, ElementRef, OnDestroy } from '@angular/core';
import { Observable, map, switchMap, catchError, of } from 'rxjs';
import { HttpErrorResponse, HttpEventType } from '@angular/common/http';
import { getHttpErrorMessage } from 'src/app/utils/error-handler';
import { ToastrService } from 'ngx-toastr';
import { GithubUpdateService } from 'src/app/services/github-update.service';
import { SystemApiService } from 'src/app/services/system.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { LocalStorageService } from 'src/app/local-storage.service';
import { ModalComponent } from '../modal/modal.component';
import { FirmwareChecksum, SystemInfo } from 'src/app/generated/models';
import { AsyncPipe } from '@angular/common';
import { CheckboxComponent } from '../checkbox/checkbox.component';
import { FormControl, FormsModule, ReactiveFormsModule } from '@angular/forms';

import { ProgressbarComponent } from '../progressbar/progressbar.component';

const IGNORE_RELEASE_CHECK_WARNING = 'IGNORE_RELEASE_CHECK_WARNING';

export type FirmwareVerifyStatus = 'idle' | 'checking' | 'match' | 'mismatch' | 'no-release' | 'no-digest' | 'error';

@Component({
  selector: 'app-update',
  templateUrl: './update.component.html',
  styleUrls: ['./update.component.scss'],
  imports: [ModalComponent, CheckboxComponent, ProgressbarComponent, FormsModule, ReactiveFormsModule, AsyncPipe]
})
export class UpdateComponent implements OnDestroy {

  public firmwareUpdateProgress: number = 0;
  public websiteUpdateProgress: number = 0;

  public checkLatestRelease: boolean = false;
  public latestRelease$: Observable<any>;
  public latestEspMinerAsset$: Observable<any>;

  public info$: Observable<SystemInfo>;
  public otaLocked = true;
  public otaButtonRequiredControl = new FormControl(true, { nonNullable: true });
  public savingOtaProtection = false;
  public otaPinPending = false;
  public otaPinActive = false;
  public otaPinInput = '';
  public requestingOtaPin = false;
  public submittingOtaPin = false;

  @ViewChild('firmwareUpload') firmwareUpload!: ElementRef<HTMLInputElement>;
  @ViewChild('websiteUpload') websiteUpload!: ElementRef<HTMLInputElement>;

  @ViewChild('privacyModal') privacyModal?: ModalComponent;
  @ViewChild('progressModal') progressModal?: ModalComponent;

  public updateTarget: string = '';
  public updateStatus: 'progress' | 'success' | 'error' = 'progress';
  public updateMessage: string = '';

  public verifyStatus: FirmwareVerifyStatus = 'idle';
  public deviceChecksum: FirmwareChecksum | null = null;
  public releaseChecksum: string | null = null;
  public verifyReleaseUrl: string | null = null;

  private currentVersion: string | undefined = undefined;
  private pendingGithubAction: (() => void) | null = null;
  private pendingOtaButtonRequired: boolean | null = null;
  private otaPinPendingTimer: ReturnType<typeof setTimeout> | null = null;

  constructor(
    private systemService: SystemApiService,
    private liveDataService: LiveDataService,
    private toastrService: ToastrService,
    private githubUpdateService: GithubUpdateService,
    private localStorageService: LocalStorageService,
  ) {
    this.latestRelease$ = this.githubUpdateService.getReleases().pipe(map(releases => {
      return (releases as any)[0];
    }));

    this.latestEspMinerAsset$ = this.latestRelease$.pipe(
      map((release: any) => release?.assets?.find((asset: any) => asset.name === 'esp-miner.bin'))
    );

    this.info$ = this.liveDataService.info$;

    // Reload page if firmware version changes
    this.liveDataService.info$.subscribe(info => {
      const buttonRequired = info.otaButtonRequired !== 0;
      if (buttonRequired === this.pendingOtaButtonRequired &&
          (!buttonRequired || info.otaUnlockRemaining === 0)) {
        this.pendingOtaButtonRequired = null;
      }
      if (this.pendingOtaButtonRequired === null) {
        this.otaLocked = buttonRequired && !(info.otaUnlockRemaining > 0);
        if (!this.otaLocked) {
          this.otaPinPending = false;
          this.otaPinActive = false;
          this.otaPinInput = '';
          this.clearOtaPinPendingTimer();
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
      if (this.currentVersion === undefined) {
        this.currentVersion = info.version;
      } else if (info.version !== this.currentVersion) {
        window.location.reload();
      }
    });

    // Reload page when device comes back online after a successful update
    this.liveDataService.connected$.subscribe(connected => {
      if (connected && this.updateStatus === 'success') {
        window.location.reload();
      }
      if (connected && this.otaLocked) {
        this.refreshOtaPinStatus();
      }
    });
  }

  onFileSelected(event: Event, target: 'websiteUpload' | 'firmwareUpload') {
    const input = event.target as HTMLInputElement;
    if (input.files && input.files.length > 0) {
      const file = input.files[0];
      if (target === 'websiteUpload') {
        this.otaWWWUpdate(file);
      } else {
        this.otaUpdate(file);
      }
    }
  }

  otaUpdate(file: File) {
    if (this.firmwareUpload) {
      this.firmwareUpload.nativeElement.value = '';
    }

    if (file.name != 'esp-miner.bin') {
      this.toastrService.error('Incorrect file, looking for esp-miner.bin.');
      return;
    }

    if (this.otaLocked) {
      this.toastrService.error('Press the BOOT button to unlock updates for 120 seconds.');
      return;
    }

    this.updateTarget = 'Firmware';
    this.updateStatus = 'progress';
    this.updateMessage = '';
    if (this.progressModal) {
      this.progressModal.isVisible = true;
    }

    this.systemService.performOTAUpdate(file)
      .subscribe({
        next: (event: any) => {
          if (event.type === HttpEventType.UploadProgress) {
            this.firmwareUpdateProgress = Math.round((event.loaded / (event.total as number)) * 100);
          } else if (event.type === HttpEventType.Response) {
            if (event.ok) {
              this.updateStatus = 'success';
              this.updateMessage = 'Firmware updated. The page will reload when the device comes back online.';
            } else {
              this.updateStatus = 'error';
              this.updateMessage = event.statusText || 'An unknown error occurred.';
            }
          }
          else if (event instanceof HttpErrorResponse)
          {
            this.updateStatus = 'error';
            this.updateMessage = getHttpErrorMessage(event);
          }
        },
        error: (err) => {
          this.updateStatus = 'error';
          this.updateMessage = getHttpErrorMessage(err);
        },
        complete: () => {
          this.firmwareUpdateProgress = 0;
        }
      });
  }

  otaWWWUpdate(file: File) {
    if (this.websiteUpload) {
      this.websiteUpload.nativeElement.value = '';
    }

    if (file.name != 'www.bin') {
      this.toastrService.error('Incorrect file, looking for www.bin.');
      return;
    }

    if (this.otaLocked) {
      this.toastrService.error('Press the BOOT button to unlock updates for 120 seconds.');
      return;
    }

    this.updateTarget = 'AxeOS';
    this.updateStatus = 'progress';
    this.updateMessage = '';
    if (this.progressModal) {
      this.progressModal.isVisible = true;
    }

    this.systemService.performWWWOTAUpdate(file)
      .subscribe({
        next: (event: any) => {
          if (event.type === HttpEventType.UploadProgress) {
            this.websiteUpdateProgress = Math.round((event.loaded / (event.total as number)) * 100);
          } else if (event.type === HttpEventType.Response) {
            if (event.ok) {
              this.updateStatus = 'success';
              this.updateMessage = 'AxeOS updated. The page will reload when the device comes back online.';
            } else {
              this.updateStatus = 'error';
              this.updateMessage = event.statusText || 'An unknown error occurred.';
            }
          }
          else if (event instanceof HttpErrorResponse)
          {
            this.updateStatus = 'error';
            this.updateMessage = getHttpErrorMessage(event);
          }
        },
        error: (err) => {
          this.updateStatus = 'error';
          this.updateMessage = getHttpErrorMessage(err);
        },
        complete: () => {
          this.websiteUpdateProgress = 0;
        }
      });
  }

  // https://gist.github.com/elfefe/ef08e583e276e7617cd316ba2382fc40
  public simpleMarkdownParser(markdown: string): string {
    const toHTML = markdown
      .replace(/^#{1,6}\s+(.+)$/gim, '<h4 class="mt-2">$1</h4>') // Headlines
      .replace(/\*\*(.+?)\*\*|__(.+?)__/gim, '<b>$1</b>') // Bold text
      .replace(/\*(.+?)\*|_(.+?)_/gim, '<i>$1</i>') // Italic text
      .replace(/\[(.*?)\]\((.*?)\s?(?:"(.*?)")?\)/gm, '<a href="$2" class="underline text-white" target="_blank">$1</a>') // Markdown links
      .replace(/(https?:\/\/github\.com\/.+\/(.+[^\s])+)/gim, (match, p1, p2) => `<a href="${p1}" target="_blank">${match.includes('/pull/') ? '#' : ''}${p2}</a>`) // Regular links
      .replace(/@([^\s]+)/gim, ' <a href="https://github.com/$1" target="_blank">@$1</a> ') // Username links
      .replace(/^\s*[-+*]\s?(.+)$/gim, '<li>$1</li>') // Unordered list
      .replace(/`([^`]+)`/gim, '<code class="bg-surface-100 rounded px-1">$1</code>') // Code
      .replace(/\r\n\r\n/gim, '<br>'); // Breaks

    return toHTML.trim();
  }

  public handleReleaseCheck(): void {
    this.requestGithubAccess(() => this.checkLatestRelease = true);
  }

  public handleFirmwareVerify(): void {
    this.requestGithubAccess(() => this.verifyFirmware());
  }

  private requestGithubAccess(action: () => void): void {
    if (this.localStorageService.getBool(IGNORE_RELEASE_CHECK_WARNING)) {
      action();
    } else {
      this.pendingGithubAction = action;
      if (this.privacyModal) {
        this.privacyModal.isVisible = true;
      }
    }
  }

  public continueReleaseCheck(skipWarning: boolean): void {
    this.pendingGithubAction?.();
    this.pendingGithubAction = null;
    if (this.privacyModal) {
      this.privacyModal.isVisible = false;
    }

    if (!skipWarning) {
      return;
    }

    this.localStorageService.setBool(IGNORE_RELEASE_CHECK_WARNING, true);
  }

  public verifyFirmware(): void {
    this.verifyStatus = 'checking';
    this.deviceChecksum = null;
    this.releaseChecksum = null;
    this.verifyReleaseUrl = null;

    this.systemService.getFirmwareChecksum().pipe(
      switchMap(checksum => {
        this.deviceChecksum = checksum;
        return this.githubUpdateService.getReleaseByTag(checksum.version).pipe(
          catchError((err: HttpErrorResponse) => {
            if (err.status === 404) {
              return of(null);
            }
            throw err;
          })
        );
      })
    ).subscribe({
      next: release => {
        if (!release) {
          this.verifyStatus = 'no-release';
          return;
        }

        this.verifyReleaseUrl = release.html_url;
        const digest = release.assets?.find(asset => asset.name === 'esp-miner.bin')?.digest;
        if (!digest?.startsWith('sha256:')) {
          this.verifyStatus = 'no-digest';
          return;
        }

        this.releaseChecksum = digest.substring('sha256:'.length).toLowerCase();
        this.verifyStatus = this.releaseChecksum === this.deviceChecksum?.sha256.toLowerCase() ? 'match' : 'mismatch';
      },
      error: err => {
        this.verifyStatus = 'error';
        this.toastrService.error(`Firmware verification failed. ${getHttpErrorMessage(err)}`);
      }
    });
  }

  public switchPartition(label: string): void {
    if (this.otaLocked) {
      this.toastrService.error('Press the BOOT button to unlock firmware activation for 120 seconds.');
      return;
    }
    if (confirm(`Set ${label} as the next boot partition? The device will restart to apply this change.`)) {
      this.systemService.switchBootPartition(label).subscribe({
        next: (resp) => {
          this.toastrService.success(resp.message);
        },
        error: (err) => {
          this.toastrService.error(err.error?.message || err.message || 'Failed to switch partition');
        }
      });
    }
  }

  public restart(): void {
    if (confirm('Are you sure you want to restart the device?')) {
      this.systemService.restart().subscribe({
        next: () => {
          this.toastrService.success('Restart command sent.');
        },
        error: (err) => {
          this.toastrService.error(err.error?.message || err.message || 'Failed to restart device');
        }
      });
    }
  }

  public toggleCustomWWW(checked: boolean): void {
    const value = checked ? 1 : 0;
    this.systemService.updateSystem('', { useCustomWWW: value }).subscribe({
      next: () => {
        this.toastrService.success(
          `Web UI source changed to ${checked ? 'Custom' : 'Embedded'}. A device restart is required to apply the change.`,
          'Setting Saved',
          { timeOut: 8000 }
        );
      },
      error: (err) => {
        this.toastrService.error(`Failed to change Web UI source. ${getHttpErrorMessage(err)}`);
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
        if (!checked) {
          this.otaButtonRequiredControl.enable();
        }
        this.toastrService.success(checked ? 'Update button protection enabled.' : 'Update button protection disabled. Remote updates are allowed.');
      },
      error: (err) => {
        this.savingOtaProtection = false;
        this.otaButtonRequiredControl.setValue(!checked);
        if (!this.otaLocked) {
          this.otaButtonRequiredControl.enable();
        }
        this.toastrService.error(`Failed to change update protection. ${getHttpErrorMessage(err)}`);
      }
    });
  }

  public ngOnDestroy(): void {
    this.clearOtaPinPendingTimer();
  }

  private clearOtaPinPendingTimer(): void {
    if (this.otaPinPendingTimer !== null) {
      clearTimeout(this.otaPinPendingTimer);
      this.otaPinPendingTimer = null;
    }
  }

  private scheduleOtaPinPendingRefresh(remainingSeconds: number): void {
    this.clearOtaPinPendingTimer();
    if (remainingSeconds <= 0) {
      return;
    }
    this.otaPinPendingTimer = setTimeout(() => {
      this.otaPinPendingTimer = null;
      this.refreshOtaPinStatus();
    }, remainingSeconds * 1000);
  }

  public refreshOtaPinStatus(): void {
    this.systemService.getOtaPinStatus().subscribe({
      next: (status) => {
        this.otaPinPending = status.pending;
        this.otaPinActive = status.active;
        if (status.pending) {
          this.scheduleOtaPinPendingRefresh(status.pendingRemaining);
        } else {
          this.clearOtaPinPendingTimer();
        }
        if (!status.active) {
          this.otaPinInput = '';
        }
      },
      error: () => {}
    });
  }

  public requestOtaPin(): void {
    this.requestingOtaPin = true;
    this.systemService.requestOtaPin().subscribe({
      next: (res) => {
        this.requestingOtaPin = false;
        this.otaPinPending = res.pending;
        if (res.pending) {
          this.scheduleOtaPinPendingRefresh(res.pendingRemaining);
        } else {
          this.clearOtaPinPendingTimer();
        }
        this.toastrService.info(res.message);
      },
      error: (err) => {
        this.requestingOtaPin = false;
        this.toastrService.error(getHttpErrorMessage(err));
        this.refreshOtaPinStatus();
      }
    });
  }

  public submitOtaPin(): void {
    const pin = this.otaPinInput.trim();
    if (!/^\d{6}$/.test(pin)) {
      return;
    }
    this.submittingOtaPin = true;
    this.systemService.unlockOtaWithPin(pin).subscribe({
      next: () => {
        this.submittingOtaPin = false;
        this.otaPinActive = false;
        this.otaPinPending = false;
        this.otaPinInput = '';
        this.clearOtaPinPendingTimer();
        this.otaLocked = false;
        this.otaButtonRequiredControl.enable();
        this.toastrService.success('Updates unlocked for 120 seconds.');
      },
      error: (err) => {
        this.submittingOtaPin = false;
        this.otaPinInput = '';
        this.toastrService.error(getHttpErrorMessage(err));
        if (err instanceof HttpErrorResponse && (err.status === 409 || err.error?.attemptsLeft === 0)) {
          this.otaPinActive = false;
        }
      }
    });
  }
}
