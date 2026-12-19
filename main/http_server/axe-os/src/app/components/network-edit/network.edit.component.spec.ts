import { ComponentFixture, TestBed } from '@angular/core/testing';
import { provideHttpClient } from '@angular/common/http';
import { provideToastr } from 'ngx-toastr';
import { BehaviorSubject, of } from 'rxjs';
import { NetworkEditComponent } from './network.edit.component';
import { DialogService } from 'src/app/services/dialog.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { SystemApiService } from 'src/app/services/system.service';

describe('NetworkEditComponent', () => {
  let component: NetworkEditComponent;
  let fixture: ComponentFixture<NetworkEditComponent>;
  let info$: BehaviorSubject<any>;
  let systemService: SystemApiService;

  beforeEach(() => {
    info$ = new BehaviorSubject<any>({
      hostname: 'bitaxe',
      ssid: 'TestWiFi',
      useNTP: true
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
    systemService = TestBed.inject(SystemApiService);
    fixture = TestBed.createComponent(NetworkEditComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  it('saves hostname without requiring restart', () => {
    spyOn(systemService, 'updateSystem').and.returnValue(of({}));
    const hostnameControl = component.form.get('hostname')!;
    hostnameControl.markAsDirty();
    hostnameControl.setValue('bitaxe-2');
    component.updateSystem();

    expect(systemService.updateSystem).toHaveBeenCalled();
    expect(component.savedChanges).toBeFalse();
  });
});
