import { Component, inject } from '@angular/core';
import { ToastItem, ToastService } from '../../services/toast.service';

@Component({
  selector: 'app-toast-container',
  templateUrl: './toast-container.component.html',
  styleUrls: ['./toast-container.component.scss']
})
export class ToastContainerComponent {
  readonly toastService = inject(ToastService);

  onToastClick(toast: ToastItem): void {
    if (toast.tapToDismiss) {
      this.toastService.clear(toast.toastId);
    }
  }

  onCloseClick(event: Event, toastId: number): void {
    event.stopPropagation();
    this.toastService.clear(toastId);
  }
}
