import { TestBed, fakeAsync, tick } from '@angular/core/testing';
import { ToastService } from './toast.service';
import { ToastContainerComponent } from '../components/toast-container/toast-container.component';

describe('ToastService', () => {
  let service: ToastService;

  beforeEach(() => {
    TestBed.configureTestingModule({});
    service = TestBed.inject(ToastService);
  });

  afterEach(() => {
    service.clear();
  });

  it('should add and auto-dismiss toasts', fakeAsync(() => {
    service.success('Saved!', 'Settings');
    expect(service.toasts().length).toBe(1);
    expect(service.toasts()[0].type).toBe('success');
    expect(service.toasts()[0].title).toBe('Settings');
    expect(service.toasts()[0].message).toBe('Saved!');

    tick(5000);
    expect(service.toasts().length).toBe(0);
  }));

  it('should keep persistent toasts until cleared and support in-place updates', fakeAsync(() => {
    const ref = service.info('Uploading...', 'Firmware Update', {
      disableTimeOut: true,
      tapToDismiss: false,
      progressBar: true,
    });

    tick(10000);
    expect(service.toasts().length).toBe(1);

    service.update(ref.toastId, { message: 'Flashing...', progress: 65 });
    expect(service.toasts()[0].message).toBe('Flashing...');
    expect(service.toasts()[0].progress).toBe(65);

    service.update(ref.toastId, { progress: 150 });
    expect(service.toasts()[0].progress).toBe(100);

    service.clear(ref.toastId);
    expect(service.toasts().length).toBe(0);
  }));

  it('should clear all toasts when called without toastId', () => {
    service.error('First');
    service.warning('Second');
    expect(service.toasts().length).toBe(2);

    service.clear();
    expect(service.toasts().length).toBe(0);
  });
});

describe('ToastContainerComponent', () => {
  it('should render active toasts and dismiss on tap when enabled', () => {
    TestBed.configureTestingModule({
      imports: [ToastContainerComponent],
    });
    const service = TestBed.inject(ToastService);
    const fixture = TestBed.createComponent(ToastContainerComponent);

    service.success('Device restarted');
    fixture.detectChanges();

    const alertEl: HTMLElement | null = fixture.nativeElement.querySelector('[role="alert"]');
    expect(alertEl).toBeTruthy();
    expect(alertEl?.textContent).toContain('Device restarted');

    alertEl?.click();
    fixture.detectChanges();
    expect(service.toasts().length).toBe(0);
  });
});
