import { TestBed, fakeAsync, tick } from '@angular/core/testing';
import { HttpErrorResponse } from '@angular/common/http';
import { EMPTY, of, throwError } from 'rxjs';
import { IConnectionError, LiveDataService } from './live-data.service';
import { SystemApiService } from './system.service';
import { AuthService } from './auth.service';
import { environment } from 'src/environments/environment';

describe('LiveDataService connectionError$', () => {
  let service: LiveDataService;
  let mockSystemApiService: jasmine.SpyObj<SystemApiService>;
  let originalMock: boolean;

  beforeEach(() => {
    originalMock = environment.mock;
    environment.mock = false;

    mockSystemApiService = jasmine.createSpyObj('SystemApiService', ['getInfo']);
    mockSystemApiService.getInfo.and.returnValue(of({ version: 'v2.16.0', uptimeSeconds: 10 } as any));

    TestBed.configureTestingModule({
      providers: [
        LiveDataService,
        { provide: SystemApiService, useValue: mockSystemApiService },
        {
          provide: AuthService,
          useValue: {
            getCredentials: () => null,
            setReadAuthRequired: () => {},
            credentialsChanged$: of()
          }
        }
      ]
    });

    service = TestBed.inject(LiveDataService);
  });

  afterEach(() => {
    environment.mock = originalMock;
  });

  it('waits 5s before showing the banner, counts from lastContactAt across repeated failures, and clears on reconnect', fakeAsync(() => {
    let fakeNow = 1_700_000_000_000;
    spyOn(Date, 'now').and.callFake(() => fakeNow);

    const emitted: IConnectionError[] = [];
    const sub = service.connectionError$.subscribe(err => emitted.push(err));

    expect(emitted[emitted.length - 1]).toEqual({ duration: 0, startTime: null });

    const outageStart = fakeNow;
    (service as any).markConnected();
    (service as any).markDisconnected();
    tick(0);
    // Still within 5s grace period
    expect(emitted[emitted.length - 1]).toEqual({ duration: 0, startTime: null });

    // At 5s, banner appears starting at 5 seconds
    fakeNow += 5_000;
    tick(1_000);
    expect(emitted[emitted.length - 1]).toEqual({ duration: 5, startTime: outageStart });

    // Advance another 25s and trigger another failure: startTime must not reset
    fakeNow += 25_000;
    tick(1_000);
    (service as any).markDisconnected();
    expect(emitted[emitted.length - 1]).toEqual({ duration: 30, startTime: outageStart });

    // Recovery clears the error and stops the periodic timer
    (service as any).markConnected();
    expect(emitted[emitted.length - 1]).toEqual({ duration: 0, startTime: null });

    sub.unsubscribe();
  }));

  it('shows full elapsed time immediately when a silent timeout occurs after 10s', fakeAsync(() => {
    let fakeNow = 1_700_000_000_000;
    spyOn(Date, 'now').and.callFake(() => fakeNow);

    const emitted: IConnectionError[] = [];
    const sub = service.connectionError$.subscribe(err => emitted.push(err));

    const lastHeard = fakeNow;
    (service as any).markConnected();
    fakeNow += 10_000;
    (service as any).markDisconnected();
    tick(0);

    expect(emitted[emitted.length - 1]).toEqual({ duration: 10, startTime: lastHeard });

    (service as any).markConnected();
    sub.unsubscribe();
  }));

  it('does not mark the device unreachable when getInfo returns 401 Unauthorized', fakeAsync(() => {
    let fakeNow = 1_700_000_000_000;
    spyOn(Date, 'now').and.callFake(() => fakeNow);
    spyOn(LiveDataService.prototype as any, 'connect').and.returnValue(EMPTY);

    mockSystemApiService.getInfo.and.returnValue(
      throwError(() => new HttpErrorResponse({ status: 401, statusText: 'Unauthorized' }))
    );

    TestBed.resetTestingModule();
    TestBed.configureTestingModule({
      providers: [
        LiveDataService,
        { provide: SystemApiService, useValue: mockSystemApiService },
        {
          provide: AuthService,
          useValue: {
            getCredentials: () => null,
            setReadAuthRequired: () => {},
            credentialsChanged$: of()
          }
        }
      ]
    });

    const authServiceInstance = TestBed.inject(LiveDataService);
    let latest: IConnectionError | undefined;
    const sub = authServiceInstance.connectionError$.subscribe(err => (latest = err));
    const infoSub = authServiceInstance.info$.subscribe();

    fakeNow += 10_000;
    tick(10_000);

    expect((authServiceInstance as any).disconnectedSinceSubject.value).toBeNull();
    expect(latest).toEqual({ duration: 0, startTime: null });

    infoSub.unsubscribe();
    sub.unsubscribe();
  }));
});
