import { ComponentFixture, TestBed } from '@angular/core/testing';
import { provideHttpClient } from '@angular/common/http';
import { provideToastr } from 'ngx-toastr';
import { BehaviorSubject } from 'rxjs';
import { NetworkEditComponent } from './network.edit.component';
import { DialogService } from 'src/app/services/dialog.service';
import { LiveDataService } from 'src/app/services/live-data.service';

describe('NetworkEditComponent', () => {
  let component: NetworkEditComponent;
  let fixture: ComponentFixture<NetworkEditComponent>;
  let info$: BehaviorSubject<any>;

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
    fixture = TestBed.createComponent(NetworkEditComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  it('disables authReadRequired until a password is entered', () => {
    const readControl = component.form.get('authReadRequired')!;
    const passControl = component.form.get('axeosPassword')!;

    expect(readControl.disabled).toBeTrue();

    passControl.setValue('secret');
    expect(readControl.enabled).toBeTrue();

    passControl.setValue('');
    expect(readControl.disabled).toBeTrue();
    expect(readControl.value).toBeFalse();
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
