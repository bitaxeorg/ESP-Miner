import { Injectable, NgZone, inject, signal } from '@angular/core';

export type ToastType = 'success' | 'error' | 'warning' | 'info';

export interface ToastOptions {
  timeOut?: number;
  disableTimeOut?: boolean;
  tapToDismiss?: boolean;
  closeButton?: boolean;
  progressBar?: boolean;
}

export interface ToastItem {
  toastId: number;
  type: ToastType;
  message: string;
  title?: string;
  disableTimeOut: boolean;
  tapToDismiss: boolean;
  closeButton: boolean;
  progressBar: boolean;
  progress: number;
}

export interface ToastRef {
  toastId: number;
}

const DEFAULT_TIMEOUT_MS = 5000;

@Injectable({
  providedIn: 'root'
})
export class ToastService {
  private readonly ngZone = inject(NgZone);
  private nextId = 1;
  private timers = new Map<number, ReturnType<typeof setTimeout>>();

  readonly toasts = signal<ToastItem[]>([]);

  success(message = '', title?: string, options?: ToastOptions): ToastRef {
    return this.show('success', message, title, options);
  }

  error(message = '', title?: string, options?: ToastOptions): ToastRef {
    return this.show('error', message, title, options);
  }

  warning(message = '', title?: string, options?: ToastOptions): ToastRef {
    return this.show('warning', message, title, options);
  }

  info(message = '', title?: string, options?: ToastOptions): ToastRef {
    return this.show('info', message, title, options);
  }

  show(type: ToastType, message = '', title?: string, options: ToastOptions = {}): ToastRef {
    const toastId = this.nextId++;
    const disableTimeOut = options.disableTimeOut ?? false;
    const item: ToastItem = {
      toastId,
      type,
      message,
      title,
      disableTimeOut,
      tapToDismiss: options.tapToDismiss ?? true,
      closeButton: options.closeButton ?? false,
      progressBar: options.progressBar ?? false,
      progress: 0,
    };

    this.toasts.update((list) => [...list, item]);

    if (!disableTimeOut) {
      const duration = options.timeOut ?? DEFAULT_TIMEOUT_MS;
      this.scheduleDismiss(toastId, duration);
    }

    return { toastId };
  }

  update(toastId: number, patch: Partial<Pick<ToastItem, 'title' | 'message' | 'progress'>>): void {
    this.toasts.update((list) =>
      list.map((t) => {
        if (t.toastId !== toastId) {
          return t;
        }
        const progress =
          patch.progress !== undefined
            ? Math.max(0, Math.min(100, patch.progress))
            : t.progress;
        return {
          ...t,
          title: patch.title !== undefined ? patch.title : t.title,
          message: patch.message !== undefined ? patch.message : t.message,
          progress,
        };
      })
    );
  }

  clear(toastId?: number): void {
    if (toastId === undefined) {
      this.timers.forEach((timer) => clearTimeout(timer));
      this.timers.clear();
      this.toasts.set([]);
      return;
    }

    const timer = this.timers.get(toastId);
    if (timer !== undefined) {
      clearTimeout(timer);
      this.timers.delete(toastId);
    }
    this.toasts.update((list) => list.filter((t) => t.toastId !== toastId));
  }

  pauseTimer(toastId: number): void {
    const timer = this.timers.get(toastId);
    if (timer !== undefined) {
      clearTimeout(timer);
      this.timers.delete(toastId);
    }
  }

  resumeTimer(toast: ToastItem): void {
    if (!toast.disableTimeOut && !this.timers.has(toast.toastId)) {
      this.scheduleDismiss(toast.toastId, 1500);
    }
  }

  private scheduleDismiss(toastId: number, durationMs: number): void {
    this.ngZone.runOutsideAngular(() => {
      const timer = setTimeout(() => {
        this.ngZone.run(() => {
          this.timers.delete(toastId);
          this.toasts.update((list) => list.filter((t) => t.toastId !== toastId));
        });
      }, durationMs);
      this.timers.set(toastId, timer);
    });
  }
}
