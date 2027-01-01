import { ComponentFixture, TestBed } from '@angular/core/testing';
import { FormsModule, ReactiveFormsModule } from '@angular/forms';
import { HttpClient, HttpErrorResponse, provideHttpClient } from '@angular/common/http';
import { provideToastr, ToastrService } from 'ngx-toastr';
import { of, throwError } from 'rxjs';

import { FormControl } from '@angular/forms';
import { addressValidator, SwarmComponent } from './swarm.component';
import { ModalComponent } from '../modal/modal.component';
import { TooltipTextIconComponent } from 'src/app/components/tooltip-text-icon/tooltip-text-icon.component';
import { DropdownComponent } from 'src/app/components/dropdown/dropdown.component';
import { SliderComponent } from 'src/app/components/slider/slider.component';
import { TooltipDirective } from 'src/app/directives/tooltip.directive';

import { HashSuffixPipe } from 'src/app/pipes/hash-suffix.pipe';
import { DiffSuffixPipe } from 'src/app/pipes/diff-suffix.pipe';
import { DateAgoPipe } from 'src/app/pipes/date-ago.pipe';
import { AddressPipe } from 'src/app/pipes/address.pipe';
import { SatsPipe } from 'src/app/pipes/sats.pipe';

describe('SwarmComponent', () => {
  let component: SwarmComponent;
  let fixture: ComponentFixture<SwarmComponent>;
  let httpClient: HttpClient;

  beforeEach(() => {
    TestBed.configureTestingModule({
      imports: [
        ReactiveFormsModule,
        FormsModule,
        TooltipDirective,
        DropdownComponent,
        SliderComponent,
        HashSuffixPipe,
        DiffSuffixPipe,
        DateAgoPipe,
        AddressPipe,
        SatsPipe,
        SwarmComponent,
        ModalComponent,
        TooltipTextIconComponent
      ],
      providers: [
        provideHttpClient(),
        provideToastr()
      ]
    });

    httpClient = TestBed.inject(HttpClient);
    spyOn(httpClient, 'get').and.callFake(((url: string) => {
      if (url.includes('/api/system/info')) {
        return of({ ipv4: '192.168.1.1', version: 'v2.1.2' });
      }
      return of({});
    }) as any);

    fixture = TestBed.createComponent(SwarmComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  it('rejects HTTP 200 JSON without an ASIC model during discovery', (done) => {
    const address = 'non-miner.test';

    (httpClient.get as jasmine.Spy).and.callFake((url: string) => {
      if (url.endsWith('/api/system/info')) {
        return of({ status: 'ok' });
      }
      return of({});
    });

    (component as any).fetchDevice(address).subscribe((device: any) => {
      expect(device).toBeNull();
      expect(httpClient.get).not.toHaveBeenCalledWith(`http://${address}/api/system/asic`);
      done();
    });
  });

  it('keeps an AxeOS device with any non-empty ASIC model during discovery', (done) => {
    const address = 'miner.test';
    const asicModel = 'test-asic';

    (httpClient.get as jasmine.Spy).and.callFake((url: string) => {
      if (url.endsWith('/api/system/info')) {
        return of({
          ASICModel: asicModel,
          hashRate: 500,
          sharesAccepted: 10,
          hostname: 'bitaxe-test',
          ipv4: address,
          bestDiff: 100,
          bestSessionDiff: 50
        });
      }
      if (url.endsWith('/api/system/asic')) {
        return of({ ASICModel: asicModel, asicCount: 1 });
      }
      return of({});
    });

    (component as any).fetchDevice(address).subscribe((device: any) => {
      expect(device?.ASICModel).toBe(asicModel);
      expect(device?.hostname).toBe('bitaxe-test');
      expect(device?.connectionAddress).toBe(address);
      done();
    });
  });

  it('keeps a legacy AxeOS device when the optional ASIC endpoint is unavailable', (done) => {
    const address = 'legacy-miner.test';
    const asicModel = 'legacy-asic';

    (httpClient.get as jasmine.Spy).and.callFake((url: string) => {
      if (url.endsWith('/api/system/info')) {
        return of({
          ASICModel: asicModel,
          hashRate: 500,
          sharesAccepted: 10,
          hostname: 'legacy-miner',
          ipv4: address,
          bestDiff: 100,
          bestSessionDiff: 50
        });
      }
      if (url.endsWith('/api/system/asic')) {
        return throwError(() => ({ status: 404 }));
      }
      return of({});
    });

    (component as any).fetchDevice(address).subscribe((device: any) => {
      expect(device?.ASICModel).toBe(asicModel);
      expect(device?.hostname).toBe('legacy-miner');
      done();
    });
  });

  it('ignores malformed optional ASIC enrichment for an identified AxeOS device', (done) => {
    const address = 'miner-with-invalid-enrichment.test';
    const asicModel = 'test-asic';

    (httpClient.get as jasmine.Spy).and.callFake((url: string) => {
      if (url.endsWith('/api/system/info')) {
        return of({
          ASICModel: asicModel,
          hashRate: 500,
          sharesAccepted: 10,
          hostname: 'identified-miner',
          ipv4: address,
          bestDiff: 100,
          bestSessionDiff: 50
        });
      }
      if (url.endsWith('/api/system/asic')) {
        return of({ status: 'not-supported' });
      }
      return of({});
    });

    (component as any).fetchDevice(address).subscribe((device: any) => {
      expect(device?.ASICModel).toBe(asicModel);
      expect(device?.hostname).toBe('identified-miner');
      expect(device?.status).toBeUndefined();
      done();
    });
  });

  describe('miner response validation', () => {
    const address = 'validation-miner.test';
    const validInfo = {
      ASICModel: 'future-asic',
      hashRate: 0,
      hashRate_10m: 100,
      sharesAccepted: 0,
      hostname: 'validation-miner',
      ipv4: '192.168.1.99',
      bestDiff: 0,
      bestSessionDiff: 0
    };
    const invalidResponses: { name: string, info: any }[] = [
      { name: 'null response', info: null },
      { name: 'array response', info: [] },
      { name: 'unrelated JSON', info: { status: 'ok' } },
      { name: 'ASIC model only', info: { ASICModel: 'BM1370' } },
      ...[undefined, null, '', '  ', 1370].map(value => ({
        name: `invalid ASICModel ${JSON.stringify(value)}`,
        info: { ...validInfo, ASICModel: value }
      })),
      ...['hashRate', 'sharesAccepted'].flatMap(field =>
        [undefined, null, '0', false, -1, NaN, Infinity, -Infinity].map(value => ({
          name: `invalid ${field} ${String(value)}`,
          info: { ...validInfo, [field]: value }
        }))
      )
    ];

    function mockResponse(info: any) {
      component.swarm = [];
      spyOn<any>(component, 'saveSwarmData');
      const get = httpClient.get as jasmine.Spy;
      get.calls.reset();
      get.and.callFake((url: string) => {
        if (url.endsWith('/api/system/info')) {
          return of(info);
        }
        if (url.endsWith('/api/system/asic')) {
          return of({ ASICModel: 'future-asic', asicCount: 1 });
        }
        return of({});
      });
    }

    for (const { name, info } of invalidResponses) {
      it(`rejects ${name} during discovery`, () => {
        mockResponse(info);
        let result: any = undefined;
        (component as any).fetchDevice(address).subscribe((device: any) => result = device);
        expect(result).toBeNull();
        expect(httpClient.get).not.toHaveBeenCalledWith(`http://${address}/api/system/asic`);
      });

      it(`rejects ${name} when manually adding a device`, () => {
        mockResponse(info);
        component.form.patchValue({ manualAddAddress: address });
        component.add();
        expect(component.swarm).toEqual([]);
        expect(httpClient.get).not.toHaveBeenCalledWith(`http://${address}/api/system/asic`);
      });
    }

    for (const stats of [
      { hashRate: 0, sharesAccepted: 0 },
      { hashRate: 500.5, sharesAccepted: 10 }
    ]) {
      it(`accepts mining stats ${JSON.stringify(stats)} during discovery`, () => {
        mockResponse({ ...validInfo, ...stats });
        let result: any;
        (component as any).fetchDevice(address).subscribe((device: any) => result = device);
        expect(result?.ASICModel).toBe('future-asic');
        expect(result?.hashRate).toBe(stats.hashRate);
        expect(result?.sharesAccepted).toBe(stats.sharesAccepted);
        expect(result?.asicCount).toBe(1);
      });

      it(`accepts mining stats ${JSON.stringify(stats)} when manually adding a device`, () => {
        mockResponse({ ...validInfo, ...stats });
        component.form.patchValue({ manualAddAddress: address });
        component.add();
        expect(component.swarm.length).toBe(1);
        expect(component.swarm[0].ASICModel).toBe('future-asic');
        expect(component.swarm[0].hashRate).toBe(stats.hashRate);
        expect(component.swarm[0].sharesAccepted).toBe(stats.sharesAccepted);
        expect(component.swarm[0].asicCount).toBe(1);
      });
    }
  });

  it('marks a saved device unavailable when its address no longer answers as a miner', () => {
    spyOn<any>(component, 'saveSwarmData');
    component.swarm = [{ address: 'miner', connectionAddress: '192.168.1.99', ASICModel: 'BM1370', hashRate: 1000, sharesAccepted: 5, notAccessible: false } as any];
    (httpClient.get as jasmine.Spy).and.returnValue(of({ status: 'ok' }));

    component.refreshList(false);

    expect(component.swarm.length).toBe(1);
    expect(component.swarm[0].notAccessible).toBeTrue();
    expect(component.swarm[0].hashRate).toBe(0);
    expect(component.isRefreshing).toBeFalse();
  });

  it('gives a manually added device a model and color when the ASIC endpoint fails', () => {
    spyOn<any>(component, 'saveSwarmData');
    component.swarm = [];
    (httpClient.get as jasmine.Spy).and.callFake((url: string) => url.endsWith('/api/system/asic')
      ? throwError(() => ({ status: 404 }))
      : of({ ASICModel: 'BM1370', hashRate: 500, sharesAccepted: 1, hostname: 'miner', ipv4: '192.168.1.99', bestDiff: 0, bestSessionDiff: 0 }));
    component.form.patchValue({ manualAddAddress: '192.168.1.99' });

    component.add();

    expect(component.swarm.length).toBe(1);
    expect(component.swarm[0].deviceModel).toBeTruthy();
    expect(component.swarm[0]['swarmColor']).toBeTruthy();
  });

  it('should identify non-hashing devices and calculate totals correctly', () => {
    const device1 = { IP: '192.168.1.100', hashRate: 1500, power: 120, bestDiff: 2000, miningPaused: false };
    const device2 = { IP: '192.168.1.101', hashRate: 1600, power: 130, bestDiff: 2500, miningPaused: true }; // paused
    const device3 = { IP: '192.168.1.102', hashRate: 0, power: 10, bestDiff: 0, miningPaused: false }; // not hashing (0 hashrate)
    const device4 = { IP: '192.168.1.103', hashRate: 1800, power: 140, bestDiff: 3000, miningPaused: false }; // hashing
    const device5 = { IP: '192.168.1.104', hashRate: 0, power: 0, bestDiff: 0, miningPaused: false, notAccessible: true }; // non-accessible

    component.swarm = [device1, device2, device3, device4, device5];

    // Check isNotHashing
    expect(component.isNotHashing(device1)).toBeFalse();
    expect(component.isNotHashing(device2)).toBeTrue();
    expect(component.isNotHashing(device3)).toBeTrue();
    expect(component.isNotHashing(device4)).toBeFalse();
    expect(component.isNotHashing(device5)).toBeTrue();

    // Call calculateTotals
    component['calculateTotals']();

    // Totals should only sum device1 and device4:
    // Hashrate: 1500 + 1800 = 3300
    // Power: 120 + 140 = 260
    // BestDiff: max(2000, 3000) = 3000 (excluding 2500 from device2)
    expect(component.totals.hashRate).toBe(3300);
    expect(component.totals.power).toBe(260);
    expect(component.totals.bestDiff).toBe(3000);

    // Hashing: device1, device4 (2 devices)
    expect(component.totals.hashingDevices).toBe(2);
    // Idle: device3 (1 device)
    expect(component.totals.idleDevices).toBe(1);
    // Paused: device2 (1 device)
    expect(component.totals.pausedDevices).toBe(1);
    // Non-accessible: device5 (1 device)
    expect(component.totals.notAccessibleDevices).toBe(1);

    // Notifications
    expect(component.getDeviceNotification(device5)).toEqual({ color: 'red', msg: 'Not accessible' });
    expect(component.getDeviceNotification(device2)).toEqual({ color: 'yellow', msg: 'Paused' });
  });

  it('uses each peer\'s own presets for low and normal frequencies', () => {
    expect(component.getDeviceNotification({ frequency: 150, frequencyOptions: [100, 200] })).toBeUndefined();
    expect(component.getDeviceNotification({ frequency: 150, frequencyOptions: [200, 300] })?.msg).toBe('Frequency Low');
  });

  it('does not guess a minimum for a legacy peer or hide higher-priority faults', () => {
    expect(component.getDeviceNotification({ frequency: 100 })).toBeUndefined();
    expect(component.getDeviceNotification({ frequency: 0 })?.msg).toBe('Frequency Low');
    expect(component.getDeviceNotification({ frequency: 100, frequencyOptions: [200], overheat_mode: 1 })?.msg).toBe('Overheated');
    expect(component.getDeviceNotification({ frequency: 100, frequencyOptions: [200], miningPaused: true })?.msg).toBe('Paused');
  });

  it('should render swarm list details and custom components when devices are present', () => {
    component.swarm = [
      {
        address: 'bitaxe-1.local',
        displayName: 'Bitaxe 1',
        connectionAddress: '192.168.1.100',
        ASICModel: 'BM1366',
        deviceModel: 'Ultra',
        swarmColor: 'purple',
        asicCount: 1,
        hashRate: 500e9,
        sharesAccepted: 100,
        sharesRejected: 1,
        bestDiff: 1000,
        bestSessionDiff: 500,
        power: 15,
        temp: 55,
        version: 'v2.1.2',
        uptimeSeconds: 3600,
        poolDifficulty: 1000
      }
    ];
    fixture.detectChanges();

    const element = fixture.nativeElement;

    // Verify that components inside the @if block are rendered
    expect(element.querySelector('app-slider')).toBeTruthy();
    expect(element.querySelector('app-modal')).toBeTruthy();
  });

  it('should reset notAccessible to false when a device responds successfully', () => {
    component.swarm = [{
      address: '192.168.1.104',
      connectionAddress: '192.168.1.104',
      notAccessible: true,
      hashRate: 0
    }];
    (httpClient.get as jasmine.Spy).and.callFake(((url: string) => {
      if (url.includes('/api/system/info')) {
        return of({ ASICModel: 'BM1370', hashRate: 0, sharesAccepted: 0, ipv4: '192.168.1.104', version: 'v2.1.2' });
      }
      return of({});
    }) as any);

    (component as any).getAllDeviceInfo(['192.168.1.104'], component.refreshErrorHandler, true).subscribe((result: any) => {
      const device = Array.isArray(result) ? result[0] : result;
      expect(device.notAccessible).toBeFalse();
    });
  });

  describe('addressValidator', () => {
    it('should allow valid IPv4 addresses', () => {
      expect(addressValidator(new FormControl('192.168.1.1'))).toBeNull();
      expect(addressValidator(new FormControl('10.0.0.1'))).toBeNull();
      expect(addressValidator(new FormControl('172.16.0.50'))).toBeNull();
    });

    it('should allow bare hostnames', () => {
      expect(addressValidator(new FormControl('bitaxe'))).toBeNull();
      expect(addressValidator(new FormControl('bitaxe-gamma-1'))).toBeNull();
      expect(addressValidator(new FormControl('miner01'))).toBeNull();
    });

    it('should allow hostnames with .local, .lan, .home.arpa, .internal, and other TLDs', () => {
      expect(addressValidator(new FormControl('bitaxe-1.local'))).toBeNull();
      expect(addressValidator(new FormControl('bitaxe-gamma-1.lan'))).toBeNull();
      expect(addressValidator(new FormControl('miner.home.arpa'))).toBeNull();
      expect(addressValidator(new FormControl('sub.corp.internal'))).toBeNull();
      expect(addressValidator(new FormControl('node-1.custom.domain'))).toBeNull();
    });

    it('should reject invalid addresses and hostnames', () => {
      expect(addressValidator(new FormControl('192.168.1.256'))).toEqual({ invalidAddress: true });
      expect(addressValidator(new FormControl('192.168.1'))).toEqual({ invalidAddress: true });
      expect(addressValidator(new FormControl('-bitaxe'))).toEqual({ invalidAddress: true });
      expect(addressValidator(new FormControl('bitaxe-'))).toEqual({ invalidAddress: true });
      expect(addressValidator(new FormControl('bitaxe..local'))).toEqual({ invalidAddress: true });
      expect(addressValidator(new FormControl('bitaxe space.lan'))).toEqual({ invalidAddress: true });
      expect(addressValidator(new FormControl('bitaxe_1.lan'))).toEqual({ invalidAddress: true });
    });

    it('should return null for empty input', () => {
      expect(addressValidator(new FormControl(''))).toBeNull();
      expect(addressValidator(new FormControl(null))).toBeNull();
    });
  });

  describe('getDeviceLink', () => {
    const mockDevice: any = {
      address: 'bitaxe-gamma-1.local',
      hostname: 'bitaxe-gamma-1',
      fullHostname: 'bitaxe-gamma-1.local',
      ipv4: '192.168.1.51',
      connectionAddress: '192.168.1.51'
    };

    it('should link via IP when dashboard is accessed via IP', () => {
      spyOn(component, 'getCurrentHostname').and.returnValue('192.168.1.50');
      expect(component.getDeviceLink(mockDevice)).toBe('192.168.1.51');
    });

    it('should link via .local when dashboard is accessed via .local', () => {
      spyOn(component, 'getCurrentHostname').and.returnValue('bitaxe-gamma-0.local');
      expect(component.getDeviceLink(mockDevice)).toBe('bitaxe-gamma-1.local');
    });

    it('should link via .lan when dashboard is accessed via .lan', () => {
      spyOn(component, 'getCurrentHostname').and.returnValue('bitaxe-gamma-0.lan');
      expect(component.getDeviceLink(mockDevice)).toBe('bitaxe-gamma-1.lan');
    });

    it('should link via .home.arpa when dashboard is accessed via .home.arpa', () => {
      spyOn(component, 'getCurrentHostname').and.returnValue('bitaxe-gamma-0.home.arpa');
      expect(component.getDeviceLink(mockDevice)).toBe('bitaxe-gamma-1.home.arpa');
    });

    it('should link via bare hostname when dashboard is accessed via bare hostname', () => {
      spyOn(component, 'getCurrentHostname').and.returnValue('bitaxe-gamma-0');
      expect(component.getDeviceLink(mockDevice)).toBe('bitaxe-gamma-1');
    });
  });

  describe('postAction', () => {
    it('shows a password required error instead of success when restart returns 401', () => {
      const toastr = TestBed.inject(ToastrService);
      const errorSpy = spyOn(toastr, 'error');
      const successSpy = spyOn(toastr, 'success');
      spyOn(window, 'confirm').and.returnValue(true);
      spyOn(httpClient, 'post').and.returnValue(
        throwError(() => new HttpErrorResponse({ status: 401, statusText: 'Unauthorized' }))
      );

      component.postAction({ connectionAddress: '192.168.1.51', hostname: 'bitaxe-1' }, 'restart');

      expect(errorSpy).toHaveBeenCalledWith('Password required', jasmine.any(String));
      expect(successSpy).not.toHaveBeenCalled();
    });
  });
});
