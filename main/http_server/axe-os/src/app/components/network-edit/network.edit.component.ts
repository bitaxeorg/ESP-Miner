import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { getHttpErrorMessage } from 'src/app/utils/error-handler';
import { Component, Input, OnInit } from '@angular/core';
import { AbstractControl, FormBuilder, FormGroup, ValidationErrors, Validators, FormsModule, ReactiveFormsModule } from '@angular/forms';
import { ToastrService } from 'ngx-toastr';
import { finalize } from 'rxjs/operators';
import { BehaviorSubject, Observable } from 'rxjs';
import { DialogService } from 'src/app/services/dialog.service';
import { LoadingService } from 'src/app/services/loading.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { SystemApiService } from 'src/app/services/system.service';
import { AuthService } from 'src/app/services/auth.service';
import { WifiNetwork } from 'src/app/generated/models';
import { first } from 'rxjs/operators';
import { ISystemUpdateResponse } from 'src/models/ISystemUpdateResponse';
import { TooltipTextIconComponent } from '../tooltip-text-icon/tooltip-text-icon.component';
import { TooltipDirective } from '../../directives/tooltip.directive';
import { CheckboxComponent } from '../checkbox/checkbox.component';
import { DropdownComponent } from '../dropdown/dropdown.component';

@Component({
  selector: 'app-network-edit',
  templateUrl: './network.edit.component.html',
  styleUrls: ['./network.edit.component.scss'],
  imports: [FormsModule, ReactiveFormsModule, TooltipTextIconComponent, TooltipDirective, CheckboxComponent, DropdownComponent]
})
export class NetworkEditComponent implements OnInit {
  private formSubject = new BehaviorSubject<FormGroup | null>(null);
  public form$: Observable<FormGroup | null> = this.formSubject.asObservable();

  public form!: FormGroup;
  public savedChanges: boolean = false;
  public scanning: boolean = false;
  public authEnabled: boolean = false;

  public networkModeOptions = [
    { label: 'Wi-Fi', value: 'wifi' },
    { label: 'Ethernet-over-USB', value: 'usb' }
  ];

  @Input() uri = '';

  constructor(
    private fb: FormBuilder,
    private systemService: SystemApiService,
    private liveDataService: LiveDataService,
    private authService: AuthService,
    private toastr: ToastrService,
    private loadingService: LoadingService,
    private http: HttpClient,
    private dialogService: DialogService
  ) {

  }
  ngOnInit(): void {
    this.liveDataService.info$
      .pipe(first(), this.loadingService.lockUIUntilComplete())
      .subscribe(info => {
        const initialValidators = (info.networkMode === 'usb') ? [] : [Validators.required];
        this.authEnabled = info.authEnabled === 1;
        this.form = this.fb.group({
          networkMode: [info.networkMode || 'wifi', [Validators.required]],
          hostname: [info.hostname, [Validators.required, Validators.pattern('^[a-zA-Z0-9-]+$')]],
          ssid: [info.ssid, initialValidators],
          wifiPass: ['*****'],
          useNTP: [info.useNTP],
          axeosPassword: [this.authEnabled ? '*****' : '', [this.axeosPasswordValidator]],
          authReadRequired: [{ value: this.authEnabled && info.authReadRequired === 1, disabled: !this.authEnabled }]
        });
        this.form.get('axeosPassword')?.valueChanges.subscribe((value: string | null) => {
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
        
        // Update validators when network mode changes
        this.form.get('networkMode')?.valueChanges.subscribe(mode => {
          const ssidControl = this.form.get('ssid');
          if (mode === 'wifi') {
            ssidControl?.setValidators([Validators.required]);
          } else {
            ssidControl?.clearValidators();
          }
          ssidControl?.updateValueAndValidity();
        });
        
        this.formSubject.next(this.form);
      });
  }


  public updateSystem() {

    const restartAlreadyPending = this.savedChanges;
    const restartRequired = this.isRestartRequired;
    const form = this.form.getRawValue();

    // Allow an empty Wi-Fi password
    form.wifiPass = form.wifiPass == null ? '' : form.wifiPass;

    if (form.wifiPass === '*****') {
      delete form.wifiPass;
    }

    form.axeosPassword = form.axeosPassword == null ? '' : form.axeosPassword;
    if (!this.form.controls['axeosPassword']?.dirty || form.axeosPassword === '*****') {
      delete form.axeosPassword;
    }
    const submittedPassword: string | undefined = form.axeosPassword;
    if (submittedPassword === '') {
      form.authReadRequired = false;
    }

    // Trim SSID to remove any leading/trailing whitespace
    if (form.ssid) {
      form.ssid = form.ssid.trim();
    }

    this.systemService.updateSystem(this.uri, form)
      .pipe(this.loadingService.lockUIUntilComplete())
      .subscribe({
        next: (response: any) => {
           const targetHost = this.authService.getHostFromUrl(this.uri);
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

           // Check if response contains redirect information (hostname change)
           if (response && response.redirect) {
             const redirectResponse = response as ISystemUpdateResponse;
             if (redirectResponse.redirect) {
               let newHostname: string;
               let redirectHost: string;
               try {
                 const parsedRedirect = new URL(redirectResponse.redirect.url);
                 newHostname = parsedRedirect.hostname;
                 redirectHost = parsedRedirect.host;
                } catch (error) {
                  console.error('Invalid redirect URL:', redirectResponse.redirect.url, error);
                  this.toastr.error('Failed to redirect due to invalid URL.');
                  return; // Skip redirect on malformed URL
                }
               const currentToken = this.authService.getCredentials(targetHost);
               if (currentToken) {
                 this.authService.setCredentials(redirectHost, currentToken);
               }
               const redirectUrl = redirectResponse.redirect.url;
               const redirectDelay = redirectResponse.redirect.delay;
               
               this.toastr.success(redirectResponse.redirect.message);
               this.toastr.info(`Redirecting to ${newHostname} in ${Math.ceil(redirectDelay / 1000)} seconds...`);
               
               setTimeout(() => {
                 window.location.href = redirectUrl;
               }, redirectDelay);
             }
             return;
           }

           // Normal success handling
           if (restartRequired) {
             this.toastr.warning('You must restart this device after saving for changes to take effect.');
           }
          this.toastr.success('Saved network settings');
          this.savedChanges = restartAlreadyPending || restartRequired;
          this.form.markAsPristine();
        },
        error: (err: HttpErrorResponse) => {
          this.toastr.error(`Could not save. ${getHttpErrorMessage(err, this.uri)}`);
          this.savedChanges = restartAlreadyPending;
        }
      });
  }

  showWifiPassword: boolean = false;
  toggleWifiPasswordVisibility() {
    this.showWifiPassword = !this.showWifiPassword;
  }

  showAxeosPassword: boolean = false;
  toggleAxeosPasswordVisibility() {
    this.showAxeosPassword = !this.showAxeosPassword;
  }

  public scanWifi() {
    this.scanning = true;
    this.http.get<{networks: WifiNetwork[]}>('/api/system/wifi/scan')
      .pipe(
        finalize(() => this.scanning = false)
      )
      .subscribe({
        next: (response) => {
          // Sort networks by signal strength (highest first)
          const networks = response.networks.sort((a, b) => b.rssi - a.rssi);

          // filter out poor Wi-Fi connections
          const poorNetworks = networks.filter(network => network.rssi >= -80);

          // Remove duplicate Network Names and show highest signal strength only
          const uniqueNetworks = poorNetworks.reduce((acc, network) => {
            if (!acc[network.ssid] || acc[network.ssid].rssi < network.rssi) {
              acc[network.ssid] = network;
            }
            return acc;
          }, {} as { [key: string]: WifiNetwork });

          // Convert the object back to an array
          const filteredNetworks = Object.values(uniqueNetworks);

          // Create dialog data
          const dialogData = filteredNetworks.map(n => ({
            label: n.ssid,
            rssi: n.rssi,
            value: n.ssid
          }));

          // Show dialog with network list
          this.dialogService.open('Select Wi-Fi Network', dialogData)
            .subscribe((selectedSsid: string) => {
              if (selectedSsid) {
                this.form.patchValue({ ssid: selectedSsid });
                this.form.get('ssid')?.markAsDirty();
              }
            });
        },
        error: (err) => {
          this.toastr.error('Failed to scan Wi-Fi networks');
        }
      });
  }

  public restart() {
    this.systemService.restart()
      .pipe(this.loadingService.lockUIUntilComplete())
      .subscribe({
        next: () => {
          this.toastr.success('Device restarted');
          this.savedChanges = false;
        },
        error: (err: HttpErrorResponse) => {
          this.toastr.error(`Could not restart. ${getHttpErrorMessage(err, this.uri)}`);
        }
      });
  }

  private axeosPasswordValidator = (control: AbstractControl): ValidationErrors | null => {
    const value = control.value ?? '';
    if (typeof value !== 'string' || value.length === 0) {
      return null;
    }
    if (control.dirty && value === '*****') {
      return { reservedPlaceholder: true };
    }
    const byteLength = new TextEncoder().encode(value).length;
    if (byteLength > 64) {
      return { maxBytes: { max: 64, actual: byteLength } };
    }
    return null;
  };

  get noRestartFields(): string[] {
    return [
      'hostname',
      'axeosPassword',
      'authReadRequired'
    ];
  }

  get isRestartRequired(): boolean {
    return Object.entries(this.form.controls)
      .some(([field, control]) => control.dirty && !this.noRestartFields.includes(field));
  }
}
