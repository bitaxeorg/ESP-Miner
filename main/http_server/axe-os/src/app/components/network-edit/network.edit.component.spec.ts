import { ComponentFixture, TestBed } from '@angular/core/testing';
import { provideHttpClient } from '@angular/common/http';
import { provideToastr } from 'ngx-toastr';
import { BehaviorSubject, of } from 'rxjs';
import { NetworkEditComponent } from './network.edit.component';
import { DialogService } from 'src/app/services/dialog.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { SystemApiService } from 'src/app/services/system.service';

describe('NetworkEditComponent', () => {
  let component: NetworkEditComponent;
  let fixture: ComponentFixture<NetworkEditComponent>;
  let info$: BehaviorSubject<any>;
  let systemService: SystemApiService;

  beforeEach(() => {
    info$ = new BehaviorSubject<any>({
      hostname: 'bitaxe',
      ssid: 'TestWiFi',
      useNTP: true,
      authEnabled: 0,
      authReadRequired: 0
    });

    TestBed.configureTestingModule({
      imports: [NetworkEditComponent],
      providers: [
        provideHttpClient(),
        provideToastr(),
        DialogService,
        { provide: LiveDataService, useValue: { info$: info$.asObservable() } }
      ]
    });
    systemService = TestBed.inject(SystemApiService);
    fixture = TestBed.createComponent(NetworkEditComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  it('disables authReadRequired when password is empty and preserves selection when replacing password', () => {
    const readControl = component.form.get('authReadRequired')!;
    const passControl = component.form.get('axeosPassword')!;

    expect(readControl.disabled).toBeTrue();

    passControl.setValue('secret');
    expect(readControl.enabled).toBeTrue();
    readControl.setValue(true);

    // Clearing to type a replacement disables checkbox without losing its checked state
    passControl.setValue('');
    expect(readControl.disabled).toBeTrue();
    expect(readControl.value).toBeTrue();

    // Typing replacement password restores enabled state with previous selection intact
    passControl.setValue('new-secret');
    expect(readControl.enabled).toBeTrue();
    expect(readControl.value).toBeTrue();
  });

  it('keeps form valid after saving a new password and replacing it with masked placeholder', () => {
    spyOn(systemService, 'updateSystem').and.returnValue(of({}));
    const passControl = component.form.get('axeosPassword')!;
    const hostnameControl = component.form.get('hostname')!;

    passControl.markAsDirty();
    passControl.setValue('new-secret');
    component.updateSystem();

    expect(passControl.value).toBe('*****');
    expect(passControl.hasError('reservedPlaceholder')).toBeFalse();
    expect(component.form.valid).toBeTrue();

    // Subsequent edit to another field keeps the form valid so Save is enabled
    hostnameControl.markAsDirty();
    hostnameControl.setValue('bitaxe-2');
    expect(component.form.dirty).toBeTrue();
    expect(component.form.valid).toBeTrue();
  });

  it('validates 64-byte UTF-8 limit and rejects reserved placeholder when dirty', () => {
    const passControl = component.form.get('axeosPassword')!;

    // 33 two-byte UTF-8 umlauts = 66 bytes (> 64 bytes)
    passControl.markAsDirty();
    passControl.setValue('ä'.repeat(33));
    expect(passControl.hasError('maxBytes')).toBeTrue();

    // 32 two-byte UTF-8 umlauts = 64 bytes (valid)
    passControl.setValue('ä'.repeat(32));
    expect(passControl.valid).toBeTrue();

    // Literal masked placeholder rejected when dirty
    passControl.setValue('*****');
    expect(passControl.hasError('reservedPlaceholder')).toBeTrue();
  });
});
