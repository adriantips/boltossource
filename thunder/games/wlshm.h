// Finished frames go straight to the compositor in shared memory. SDL would take them through OpenGL,
// and with the CPU doing OpenGL's work too that costs three times as much as drawing the game.
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

static struct
{
	struct wl_display *d; struct wl_surface *s; struct wl_event_queue *q; struct wl_shm *shm;
	struct wl_buffer *b[3]; byte *mem; size_t size; int w, h, busy[3], at; qboolean on;
} wls;

static void WLS_Global( void *u, struct wl_registry *r, uint32_t n, const char *i, uint32_t v )
{
	if( !strcmp( i, "wl_shm" )) wls.shm = wl_registry_bind( r, n, &wl_shm_interface, 1 );
}
static void WLS_Gone( void *u, struct wl_registry *r, uint32_t n ) { }
static const struct wl_registry_listener wls_reg = { WLS_Global, WLS_Gone };
static void WLS_Free( void *u, struct wl_buffer *b ) { *(int *)u = 0; }
static const struct wl_buffer_listener wls_buf = { WLS_Free };

static qboolean WLS_Create( int w, int h )
{
	SDL_SysWMinfo i;
	SDL_VERSION( &i.version );
	if( !host.hWnd || !SDL_GetWindowWMInfo( host.hWnd, &i ) || i.subsystem != SDL_SYSWM_WAYLAND ) return wls.on = false;
	wls.s = i.info.wl.surface;
	if( !wls.shm )
	{
		wls.d = i.info.wl.display; wls.q = wl_display_create_queue( wls.d );
		struct wl_display *own = wl_proxy_create_wrapper( wls.d );
		wl_proxy_set_queue( (struct wl_proxy *)own, wls.q );
		wl_registry_add_listener( wl_display_get_registry( own ), &wls_reg, NULL );
		wl_proxy_wrapper_destroy( own ); wl_display_roundtrip_queue( wls.d, wls.q );
		if( !wls.shm ) return wls.on = false;
	}
	for( int k = 0; k < 3; k++ ) if( wls.b[k] ) { wl_buffer_destroy( wls.b[k] ); wls.b[k] = NULL; wls.busy[k] = 0; }
	if( wls.mem ) munmap( wls.mem, wls.size );
	size_t one = (size_t)w * h * 4; int f = memfd_create( "frames", MFD_CLOEXEC );
	wls.mem = NULL; wls.size = one * 3; wls.w = w; wls.h = h;
	if( f < 0 || ftruncate( f, wls.size )) { if( f >= 0 ) close( f ); return wls.on = false; }
	void *m = mmap( NULL, wls.size, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0 );
	if( m == MAP_FAILED ) { close( f ); return wls.on = false; }
	wls.mem = m;
	struct wl_shm_pool *p = wl_shm_create_pool( wls.shm, f, wls.size );
	for( int k = 0; k < 3; k++ )
	{
		wls.b[k] = wl_shm_pool_create_buffer( p, one * k, w, h, w * 4, WL_SHM_FORMAT_XRGB8888 );
		wl_buffer_add_listener( wls.b[k], &wls_buf, &wls.busy[k] );
	}
	wl_shm_pool_destroy( p ); close( f );
	return wls.on = true;
}
static void *WLS_Lock( void )
{
	wl_display_dispatch_queue_pending( wls.d, wls.q );
	// All three still on their way to the screen can't last. If it does, draw over the oldest.
	for( int k = 1; k <= 3; k++ ) if( !wls.busy[( wls.at + k ) % 3] ) { wls.at = ( wls.at + k ) % 3; goto got; }
	wls.at = ( wls.at + 1 ) % 3;
got:	return wls.mem + (size_t)wls.w * wls.h * 4 * wls.at;
}
static void WLS_Flip( void )
{
	wls.busy[wls.at] = 1;
	wl_surface_attach( wls.s, wls.b[wls.at], 0, 0 );
	wl_surface_damage( wls.s, 0, 0, wls.w, wls.h );
	wl_surface_commit( wls.s ); wl_display_flush( wls.d );
}
