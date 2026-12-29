import { Component } from '@angular/core';
import { NetworkComponent } from '../network/network.component';
import { SecurityComponent } from '../security/security.component';

@Component({
  selector: 'app-ap',
  template: `
    <div class="flex flex-col gap-5">
      <app-network></app-network>
      <app-security></app-security>
    </div>
  `,
  imports: [NetworkComponent, SecurityComponent]
})
export class ApComponent {}
