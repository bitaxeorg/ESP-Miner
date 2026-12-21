import { HttpClient, HttpContext, provideHttpClient, withInterceptors } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';
import { fakeAsync, TestBed, tick } from '@angular/core/testing';
import { Subject } from 'rxjs';
import { authInterceptor, REQUEST_TIMEOUT_MS } from './auth.interceptor';
import { AuthService } from './auth.service';

describe('authInterceptor', () => {
  let http: HttpClient;
  let httpMock: HttpTestingController;
  let authService: AuthService;

  beforeEach(() => {
    localStorage.clear();
    TestBed.configureTestingModule({
      providers: [
        AuthService,
        provideHttpClient(withInterceptors([authInterceptor])),
        provideHttpClientTesting()
      ]
    });
    http = TestBed.inject(HttpClient);
    httpMock = TestBed.inject(HttpTestingController);
    authService = TestBed.inject(AuthService);
  });

  afterEach(() => {
    httpMock.verify();
    localStorage.clear();
  });

  it('adds X-Requested-With on same-origin API GET requests', () => {
    http.get('/api/system/info').subscribe();

    const req = httpMock.expectOne('/api/system/info');
    expect(req.request.headers.get('X-Requested-With')).toBe('XMLHttpRequest');
    expect(req.request.headers.has('Authorization')).toBeFalse();
    req.flush({});
  });

  it('omits custom auth/XHR headers on unauthenticated cross-origin requests for CORS compatibility', () => {
    http.get('http://192.168.1.50/api/system/info').subscribe();
    const getReq = httpMock.expectOne('http://192.168.1.50/api/system/info');
    expect(getReq.request.headers.has('X-Requested-With')).toBeFalse();
    expect(getReq.request.headers.has('Authorization')).toBeFalse();
    getReq.flush({});

    http.post('http://192.168.1.50/api/system/restart', {}).subscribe();
    const postReq = httpMock.expectOne('http://192.168.1.50/api/system/restart');
    expect(postReq.request.headers.has('X-Requested-With')).toBeFalse();
    expect(postReq.request.headers.has('Authorization')).toBeFalse();
    postReq.flush({});
  });

  it('does not time out while waiting for the user to enter a password', fakeAsync(() => {
    const promptSubject = new Subject<string | null>();
    spyOn(authService, 'prompt').and.returnValue(promptSubject.asObservable());

    let result: unknown;
    let error: unknown;
    http.post('http://192.168.1.50/api/system/restart', {}, {
      context: new HttpContext().set(REQUEST_TIMEOUT_MS, 800)
    }).subscribe({
      next: (res) => (result = res),
      error: (err) => (error = err)
    });

    const firstReq = httpMock.expectOne('http://192.168.1.50/api/system/restart');
    firstReq.flush('Unauthorized', { status: 401, statusText: 'Unauthorized' });

    // Simulate user taking 5 seconds to enter password (well past the 800 ms network timeout)
    tick(5000);
    expect(error).toBeUndefined();

    promptSubject.next('YWRtaW46c2VjcmV0');
    promptSubject.complete();

    const retryReq = httpMock.expectOne('http://192.168.1.50/api/system/restart');
    expect(retryReq.request.headers.get('Authorization')).toBe('Basic YWRtaW46c2VjcmV0');
    retryReq.flush({ ok: true });

    expect(result).toEqual({ ok: true });
  }));
});
