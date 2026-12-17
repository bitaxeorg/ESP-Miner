import { HttpContextToken, HttpEvent, HttpHandlerFn, HttpInterceptorFn, HttpRequest } from '@angular/common/http';
import { inject } from '@angular/core';
import { Observable, throwError } from 'rxjs';
import { catchError, switchMap, timeout } from 'rxjs/operators';
import { AuthService } from './auth.service';

export const REQUEST_TIMEOUT_MS = new HttpContextToken<number | null>(() => null);

export const authInterceptor: HttpInterceptorFn = (req, next) => {
  if (!isAxeOsApiRequest(req.url)) {
    return next(req);
  }

  const authService = inject(AuthService);
  const host = authService.getHostFromUrl(req.url);
  const token = authService.getCredentials(host);
  const sameOrigin = isSameOriginRequest(req.url);

  return sendWithAuth(req, next, authService, host, token, sameOrigin);
};

function sendWithAuth(
  req: HttpRequest<unknown>,
  next: HttpHandlerFn,
  authService: AuthService,
  host: string,
  attemptedToken: string | null,
  sameOrigin: boolean
): Observable<HttpEvent<unknown>> {
  let headers = req.headers;
  if (sameOrigin) {
    headers = headers.set('X-Requested-With', 'XMLHttpRequest');
  }
  if (attemptedToken) {
    headers = headers.set('Authorization', `Basic ${attemptedToken}`);
  } else if (sameOrigin && req.method !== 'GET' && !authService.isReadAuthRequired(host)) {
    headers = headers.set('Authorization', 'Basic locked');
  }
  const authReq = req.clone({ headers });
  const requestTimeout = req.context.get(REQUEST_TIMEOUT_MS);
  const attempt$ = requestTimeout !== null ? next(authReq).pipe(timeout(requestTimeout)) : next(authReq);

  return attempt$.pipe(
    catchError((error) => {
      if (error.status === 401) {
        const currentToken = authService.getCredentials(host);
        if (currentToken && currentToken !== attemptedToken) {
          return sendWithAuth(req, next, authService, host, currentToken, sameOrigin);
        }

        if (attemptedToken && currentToken === attemptedToken) {
          authService.clearCredentials(host);
        }

        return authService.prompt(host, attemptedToken ? 'Invalid password' : '').pipe(
          switchMap((newToken) => {
            if (newToken) {
              return sendWithAuth(req, next, authService, host, newToken, sameOrigin);
            }
            return throwError(() => error);
          })
        );
      }
      return throwError(() => error);
    })
  );
}

function isSameOriginRequest(url: string): boolean {
  if (url.startsWith('/api/')) {
    return true;
  }
  if (url.startsWith('http://') || url.startsWith('https://')) {
    try {
      return new URL(url).origin === window.location.origin;
    } catch {
      return false;
    }
  }
  return false;
}

function isAxeOsApiRequest(url: string): boolean {
  if (url.startsWith('/api/')) {
    return true;
  }
  if (url.startsWith('http://') || url.startsWith('https://')) {
    try {
      return new URL(url).pathname.startsWith('/api/');
    } catch {
      return false;
    }
  }
  return false;
}
