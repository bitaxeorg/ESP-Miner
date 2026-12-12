import { Injectable } from '@angular/core';
import { LocalStorageService } from '../local-storage.service';

const SKIP_RESTART_CONFIRMATION = 'SKIP_RESTART_CONFIRMATION';

@Injectable({ providedIn: 'root' })
export class RestartConfirmationService {
  constructor(private localStorage: LocalStorageService) {}

  get skipConfirmation(): boolean {
    return this.localStorage.getBool(SKIP_RESTART_CONFIRMATION);
  }

  set skipConfirmation(value: boolean) {
    this.localStorage.setBool(SKIP_RESTART_CONFIRMATION, value);
  }

  confirmRestart(): boolean {
    return this.skipConfirmation || window.confirm('Are you sure you want to restart the device?');
  }
}
