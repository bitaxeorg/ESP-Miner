import { Component, OnDestroy, Renderer2, ViewChild } from '@angular/core';
import { AsyncPipe } from '@angular/common';
import { NavigationEnd, Router, RouterOutlet } from '@angular/router';
import { filter, Observable, Subscription, Subject, takeUntil } from 'rxjs';
import { SensitiveData } from 'src/app/services/sensitive-data.service';
import { IConnectionError, LiveDataService } from 'src/app/services/live-data.service';
import { DateAgoPipe } from '../pipes/date-ago.pipe';
import { LayoutService } from "./service/app.layout.service";
import { AppSidebarComponent } from "./app.sidebar.component";
import { AppTopBarComponent } from './app.topbar.component';
import { AppFooterComponent } from './app.footer.component';
import { LoadingComponent } from '../components/loading/loading.component';

@Component({
  selector: 'app-layout',
  templateUrl: './app.layout.component.html',
  imports: [AsyncPipe, DateAgoPipe, AppTopBarComponent, AppSidebarComponent, RouterOutlet, AppFooterComponent, LoadingComponent]
})
export class AppLayoutComponent implements OnDestroy {
    private destroy$ = new Subject<void>();

    public sensitiveDataHidden: boolean = false;
    public connectionError$: Observable<IConnectionError>;

    overlayMenuOpenSubscription: Subscription;

    menuOutsideClickListener: any;

    profileMenuOutsideClickListener: any;

    @ViewChild(AppSidebarComponent) appSidebar!: AppSidebarComponent;

    @ViewChild(AppTopBarComponent) appTopbar!: AppTopBarComponent;

    constructor(
      public layoutService: LayoutService,
      public renderer: Renderer2,
      public router: Router,
      private sensitiveData: SensitiveData,
      private liveDataService: LiveDataService,
    ) {
        this.connectionError$ = this.liveDataService.connectionError$;
        this.overlayMenuOpenSubscription = this.layoutService.overlayOpen$.subscribe(() => {
            if (!this.menuOutsideClickListener) {
                this.menuOutsideClickListener = this.renderer.listen('document', 'click', event => {
                    const isOutsideClicked = !(this.appSidebar.el.nativeElement.isSameNode(event.target) || this.appSidebar.el.nativeElement.contains(event.target)
                        || this.appTopbar.menuButton.nativeElement.isSameNode(event.target) || this.appTopbar.menuButton.nativeElement.contains(event.target));

                    if (isOutsideClicked) {
                        this.hideMenu();
                    }
                });
            }

            if (this.layoutService.state.staticMenuMobileActive) {
                this.blockBodyScroll();
            }
        });

        this.router.events.pipe(
            filter(event => event instanceof NavigationEnd),
            takeUntil(this.destroy$)
        ).subscribe(() => {
            this.hideMenu();
            this.hideProfileMenu();
        });
    }

    hideMenu() {
        this.layoutService.state.overlayMenuActive = false;
        this.layoutService.state.staticMenuMobileActive = false;
        this.layoutService.state.menuHoverActive = false;
        if (this.menuOutsideClickListener) {
            this.menuOutsideClickListener();
            this.menuOutsideClickListener = null;
        }
        this.unblockBodyScroll();
    }

    hideProfileMenu() {
        this.layoutService.state.profileSidebarVisible = false;
        if (this.profileMenuOutsideClickListener) {
            this.profileMenuOutsideClickListener();
            this.profileMenuOutsideClickListener = null;
        }
    }

    blockBodyScroll(): void {
        if (document.body.classList) {
            document.body.classList.add('blocked-scroll');
        }
        else {
            document.body.className += ' blocked-scroll';
        }
    }

    unblockBodyScroll(): void {
        if (document.body.classList) {
            document.body.classList.remove('blocked-scroll');
        }
        else {
            document.body.className = document.body.className.replace(new RegExp('(^|\\b)' +
                'blocked-scroll'.split(' ').join('|') + '(\\b|$)', 'gi'), ' ');
        }
    }

    get containerClass() {
        return {
            'layout-theme-light': this.layoutService.config().colorScheme === 'light',
            'layout-theme-dark': this.layoutService.config().colorScheme === 'dark',
            'layout-overlay': this.layoutService.config().menuMode === 'overlay',
            'layout-static': this.layoutService.config().menuMode === 'static',
            'layout-static-inactive': this.layoutService.state.staticMenuDesktopInactive && this.layoutService.config().menuMode === 'static',
            'layout-overlay-active': this.layoutService.state.overlayMenuActive,
            'layout-mobile-active': this.layoutService.state.staticMenuMobileActive,
            'sensitive-data-hidden': this.sensitiveDataHidden,
        }
    }

    get isAPMode(): boolean {
        return this.router.url.startsWith('/ap');
    }

    ngOnInit() {
        this.sensitiveData.hidden
          .pipe(takeUntil(this.destroy$))
          .subscribe((hidden: boolean) => {
              this.sensitiveDataHidden = hidden;
          });
    }

    ngOnDestroy() {
        this.destroy$.next();
        this.destroy$.complete();

        if (this.overlayMenuOpenSubscription) {
            this.overlayMenuOpenSubscription.unsubscribe();
        }

        if (this.menuOutsideClickListener) {
            this.menuOutsideClickListener();
        }
    }
}
