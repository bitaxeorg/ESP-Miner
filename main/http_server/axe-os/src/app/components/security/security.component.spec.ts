import { ComponentFixture, TestBed } from '@angular/core/testing';
import { provideHttpClient, HttpErrorResponse } from '@angular/common/http';
import { ToastrService } from 'ngx-toastr';
import { BehaviorSubject, of, Subject, throwError } from 'rxjs';
import { SecurityComponent } from './security.component';
import { LiveDataService } from 'src/app/services/live-data.service';
import { SystemApiService } from 'src/app/services/system.service';
import { SystemInfo } from 'src/app/generated/models';

describe('SecurityComponent', () => {
  let component: SecurityComponent;
  let fixture: ComponentFixture<SecurityComponent>;
  let info$: BehaviorSubject<SystemInfo>;
  let systemService: SystemApiService;

  beforeEach(() => {
    info$ = new BehaviorSubject<SystemInfo>({
      version: 'test',
      display: 'SSD1306 (128x32)',
      authEnabled: 0,
      authReadRequired: 0,
      otaButtonRequired: 1,
      otaUnlockRemaining: 0
    } as SystemInfo);

    TestBed.configureTestingModule({
      imports: [SecurityComponent],
      providers: [
        provideHttpClient(),
        { provide: ToastrService, useValue: jasmine.createSpyObj('ToastrService', ['success', 'error', 'info', 'warning']) },
        { provide: LiveDataService, useValue: { info$: info$.asObservable(), connected$: of(false) } }
      ]
    });
    systemService = TestBed.inject(SystemApiService);
    spyOn(systemService, 'getSecurityPinStatus').and.returnValue(of({
      pending: false,
      pendingRemaining: 0,
      active: false,
      activeRemaining: 0,
      attemptsLeft: 0,
      unlocked: false,
      unlockRemaining: 0,
      displayActive: true
    }));
    fixture = TestBed.createComponent(SecurityComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  describe('Dashboard password', () => {
    it('disables authReadRequired when password is empty and preserves selection when replacing password', () => {
      const readControl = component.form.get('authReadRequired')!;
      const passControl = component.form.get('axeosPassword')!;

      expect(readControl.disabled).toBeTrue();

      passControl.setValue('secret');
      expect(readControl.enabled).toBeTrue();
      readControl.setValue(true);

      passControl.setValue('');
      expect(readControl.disabled).toBeTrue();
      expect(readControl.value).toBeTrue();

      passControl.setValue('new-secret');
      expect(readControl.enabled).toBeTrue();
      expect(readControl.value).toBeTrue();
    });

    it('keeps form valid after saving a new password and replacing it with masked placeholder', () => {
      spyOn(systemService, 'updateSystem').and.returnValue(of({}));
      const passControl = component.form.get('axeosPassword')!;

      passControl.markAsDirty();
      passControl.setValue('new-secret');
      component.savePasswordSettings();

      expect(passControl.value).toBe('*****');
      expect(passControl.hasError('reservedPlaceholder')).toBeFalse();
      expect(component.form.valid).toBeTrue();
    });

    it('validates 64-byte UTF-8 limit and rejects reserved placeholder when dirty', () => {
      const passControl = component.form.get('axeosPassword')!;

      passControl.markAsDirty();
      passControl.setValue('ä'.repeat(33));
      expect(passControl.hasError('maxBytes')).toBeTrue();

      passControl.setValue('ä'.repeat(32));
      expect(passControl.valid).toBeTrue();

      passControl.setValue('*****');
      expect(passControl.hasError('reservedPlaceholder')).toBeTrue();
    });
  });

  describe('Physical presence protection', () => {
    it('disables the protection checkbox while locked', () => {
      const checkbox: HTMLInputElement = fixture.nativeElement.querySelector('#otaButtonRequired');
      expect(checkbox.disabled).toBeTrue();
      expect(checkbox.checked).toBeTrue();
    });

    it('keeps the checkbox selected value on success before live data refreshes', () => {
      const response = new Subject<any>();
      const update = spyOn(systemService, 'updateSystem').and.returnValue(response);
      info$.next({ ...info$.value, otaUnlockRemaining: 120 });
      fixture.detectChanges();
      const checkbox: HTMLInputElement = fixture.nativeElement.querySelector('#otaButtonRequired');
      checkbox.click();
      fixture.detectChanges();
      expect(update).toHaveBeenCalledOnceWith('', { otaButtonRequired: 0 });
      expect(checkbox.checked).toBeFalse();
      expect(checkbox.disabled).toBeTrue();
      response.next({});
      response.complete();
      fixture.detectChanges();
      expect(checkbox.checked).toBeFalse();
      expect(checkbox.disabled).toBeFalse();
      info$.next({ ...info$.value, otaButtonRequired: 0, otaUnlockRemaining: 0 });
      fixture.detectChanges();
      expect(checkbox.checked).toBeFalse();
    });

    it('restores the checkbox after a failed request and respects an expired unlock', () => {
      const response = new Subject<any>();
      spyOn(systemService, 'updateSystem').and.returnValue(response);
      info$.next({ ...info$.value, otaUnlockRemaining: 1 });
      fixture.detectChanges();
      const checkbox: HTMLInputElement = fixture.nativeElement.querySelector('#otaButtonRequired');
      checkbox.click();
      fixture.detectChanges();
      expect(checkbox.checked).toBeFalse();
      info$.next({ ...info$.value, otaUnlockRemaining: 0 });
      response.error(new HttpErrorResponse({ status: 403 }));
      fixture.detectChanges();
      expect(checkbox.checked).toBeTrue();
      expect(checkbox.disabled).toBeTrue();
    });

    it('requests a cold-boot recovery PIN and unlocks on valid submission', () => {
      spyOn(systemService, 'requestSecurityPin').and.returnValue(of({
        pending: true,
        pendingRemaining: 120,
        message: 'Recovery PIN requested.'
      }));

      component.requestPin();
      fixture.detectChanges();
      expect(component.pinPending).toBeTrue();
      expect(fixture.nativeElement.textContent).toContain('Power-cycle the device');

      spyOn(systemService, 'unlockWithSecurityPin').and.returnValue(of({
        message: 'Device unlocked',
        otaUnlockRemaining: 120
      }));
      component.pinPending = false;
      component.pinActive = true;
      component.pinInput = '123456';
      component.submitPin();
      expect(systemService.unlockWithSecurityPin).toHaveBeenCalledWith('123456');
      expect(component.otaLocked).toBeFalse();
      expect(component.physicalUnlockRemaining).toBe(120);
    });

    it('clears active PIN state when attempts are exhausted', () => {
      spyOn(systemService, 'unlockWithSecurityPin').and.returnValue(
        throwError(() => new HttpErrorResponse({ status: 403, error: { message: 'Too many failed attempts.', attemptsLeft: 0 } }))
      );
      component.pinActive = true;
      component.pinInput = '000000';
      component.submitPin();
      expect(component.pinActive).toBeFalse();
      expect(component.pinInput).toBe('');
    });

    it('shows warnings when all protection is disabled or read-only auth is enabled', () => {
      info$.next({ ...info$.value, authEnabled: 0, otaButtonRequired: 0 });
      fixture.detectChanges();
      expect(fixture.nativeElement.textContent).toContain('Both dashboard password and physical update protection are disabled');

      component.form.get('axeosPassword')!.setValue('secret');
      component.form.get('authReadRequired')!.setValue(true);
      fixture.detectChanges();
      expect(fixture.nativeElement.textContent).toContain('Read-only auth hides the device from all unauthenticated requests');
    });

    it('refreshes pending recovery PIN status after expiry', () => {
      jasmine.clock().install();
      try {
        spyOn(systemService, 'requestSecurityPin').and.returnValue(of({
          pending: true,
          pendingRemaining: 120,
          message: 'Recovery PIN requested.'
        }));
        const statusSpy = systemService.getSecurityPinStatus as jasmine.Spy;
        statusSpy.calls.reset();

        component.requestPin();
        expect(component.pinPending).toBeTrue();
        jasmine.clock().tick(120 * 1000);
        expect(statusSpy).toHaveBeenCalledTimes(1);
        expect(component.pinPending).toBeFalse();
      } finally {
        jasmine.clock().uninstall();
      }
    });

    it('preserves runtime displayActive=false even when system info reports a configured display', () => {
      const statusSpy = systemService.getSecurityPinStatus as jasmine.Spy;
      statusSpy.and.returnValue(of({
        pending: false,
        pendingRemaining: 0,
        active: false,
        activeRemaining: 0,
        attemptsLeft: 0,
        unlocked: false,
        unlockRemaining: 0,
        displayActive: false
      }));

      component.refreshPinStatus();
      info$.next({ ...info$.value, display: 'SSD1306 (128x32)' });
      fixture.detectChanges();

      expect(component.displayActive).toBeFalse();
    });

    it('refreshes active recovery PIN status after expiry', () => {
      jasmine.clock().install();
      try {
        const statusSpy = systemService.getSecurityPinStatus as jasmine.Spy;
        statusSpy.and.returnValues(
          of({
            pending: false,
            pendingRemaining: 0,
            active: true,
            activeRemaining: 30,
            attemptsLeft: 3,
            unlocked: false,
            unlockRemaining: 0,
            displayActive: true
          }),
          of({
            pending: false,
            pendingRemaining: 0,
            active: false,
            activeRemaining: 0,
            attemptsLeft: 0,
            unlocked: false,
            unlockRemaining: 0,
            displayActive: true
          })
        );
        statusSpy.calls.reset();

        component.refreshPinStatus();
        expect(component.pinActive).toBeTrue();
        jasmine.clock().tick(30 * 1000);
        expect(statusSpy).toHaveBeenCalledTimes(2);
        expect(component.pinActive).toBeFalse();
      } finally {
        jasmine.clock().uninstall();
      }
    });

    it('retries active PIN status refresh after a transient failure', () => {
      jasmine.clock().install();
      try {
        const statusSpy = systemService.getSecurityPinStatus as jasmine.Spy;
        statusSpy.and.returnValues(
          of({
            pending: false,
            pendingRemaining: 0,
            active: true,
            activeRemaining: 10,
            attemptsLeft: 3,
            unlocked: false,
            unlockRemaining: 0,
            displayActive: true
          }),
          throwError(() => new HttpErrorResponse({ status: 500 })),
          of({
            pending: false,
            pendingRemaining: 0,
            active: false,
            activeRemaining: 0,
            attemptsLeft: 0,
            unlocked: false,
            unlockRemaining: 0,
            displayActive: true
          })
        );
        statusSpy.calls.reset();

        component.refreshPinStatus();
        expect(component.pinActive).toBeTrue();
        jasmine.clock().tick(10 * 1000);
        expect(statusSpy).toHaveBeenCalledTimes(2);
        expect(component.pinActive).toBeTrue();

        jasmine.clock().tick(5 * 1000);
        expect(statusSpy).toHaveBeenCalledTimes(3);
        expect(component.pinActive).toBeFalse();
      } finally {
        jasmine.clock().uninstall();
      }
    });
  });
});
