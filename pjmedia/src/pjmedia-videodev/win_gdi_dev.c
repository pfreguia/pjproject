/*
 * Minimal Win32/GDI video renderer for pjmedia-videodev.
 *
 * This is intentionally much smaller than the SDL renderer. Each stream owns
 * one worker thread and renders asynchronously into an HWND/HDC with
 * StretchDIBits(), keeping only the most recent pending frame.
 */
#include <pjmedia-videodev/videodev_imp.h>
#include <pjmedia/event.h>
#include <pj/assert.h>
#include <pj/log.h>
#include <pj/os.h>
#include <../../yuv/include/libyuv.h>

#ifndef WIN32_LEAN_AND_MEAN
#   define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#ifndef PJMEDIA_VIDEO_DEV_HAS_WINGDI
#   define PJMEDIA_VIDEO_DEV_HAS_WINGDI 1
#endif



#if defined(PJMEDIA_HAS_VIDEO) && PJMEDIA_HAS_VIDEO != 0 && \
    defined(PJ_WIN32) && PJ_WIN32 != 0 && \
    defined(PJMEDIA_VIDEO_DEV_HAS_WINGDI) && PJMEDIA_VIDEO_DEV_HAS_WINGDI != 0

#define THIS_FILE               "win_gdi_dev.c"
#define DEFAULT_CLOCK_RATE      90000
#define DEFAULT_WIDTH           640
#define DEFAULT_HEIGHT          480
#define DEFAULT_FPS             25
#define WINGDI_CLASS_NAME       L"pjmedia-wingdi-video"
#define WINGDI_IDLE_COLOR       RGB(10, 20, 10)

struct wingdi_fmt_info
{
    pjmedia_format_id fmt_id;
    unsigned          bit_count;
};

static struct wingdi_fmt_info wingdi_fmts[] =
{
    { PJMEDIA_FORMAT_I420, 32 }
};

struct wingdi_dev_info
{
    pjmedia_vid_dev_info info;
};

struct wingdi_factory
{
    pjmedia_vid_dev_factory base;
    pj_pool_t              *pool;
    pj_pool_factory        *pf;
    struct wingdi_dev_info *dev_info;
    unsigned                dev_count;
    pj_bool_t               wndclass_registered;
};

struct wingdi_stream
{
    pjmedia_vid_dev_stream       base;
    pjmedia_vid_dev_param        param;
    pj_pool_t                   *pool;
    pj_pool_t                   *buffer_pool;
    pj_pool_factory             *pf;
    pjmedia_vid_dev_cb           vid_cb;
    void                        *user_data;
    pj_bool_t                    is_running;
    pj_bool_t                    owns_window;
    HWND                         hwnd;
    pjmedia_rect_size            src_size;
    const pjmedia_video_format_info *vfi;
    pjmedia_video_apply_fmt_param vafp;
    BITMAPINFO                   bmi;
    HBRUSH                       idle_brush;
    pj_uint8_t                  *rgb_buf;
    pj_size_t                    rgb_buf_size;
    pj_size_t                    rgb_buf_capacity;
    pj_mutex_t                  *mutex;
    pj_mutex_t                  *render_mutex;
    pj_event_t                  *frame_event;
    pj_thread_t                 *render_thread;
    pj_uint8_t                  *pending_buf;
    pj_uint8_t                  *render_buf;
    pj_size_t                    i420_buf_size;
    pj_size_t                    i420_buf_capacity;
    pj_size_t                    pending_size;
    unsigned                     format_generation;
    unsigned                     pending_generation;
    unsigned                     render_generation;
    volatile LONG                stream_generation;
    pj_bool_t                    frame_pending;
    pj_bool_t                    redraw_pending;
    pj_bool_t                    render_buf_valid;
    pj_bool_t                    is_blank;
    pj_bool_t                    is_quitting;
    pj_timestamp                 last_ts;
};

static LONG stream_generation_read(struct wingdi_stream *strm)
{
    return InterlockedCompareExchange(&strm->stream_generation, 0, 0);
}

static pj_status_t wingdi_factory_init(pjmedia_vid_dev_factory *f);
static pj_status_t wingdi_factory_destroy(pjmedia_vid_dev_factory *f);
static pj_status_t wingdi_factory_refresh(pjmedia_vid_dev_factory *f);
static unsigned    wingdi_factory_get_dev_count(pjmedia_vid_dev_factory *f);
static pj_status_t wingdi_factory_get_dev_info(pjmedia_vid_dev_factory *f,
                                               unsigned index,
                                               pjmedia_vid_dev_info *info);
static pj_status_t wingdi_factory_default_param(pj_pool_t *pool,
                                                pjmedia_vid_dev_factory *f,
                                                unsigned index,
                                                pjmedia_vid_dev_param *param);
static pj_status_t wingdi_factory_create_stream(
                                        pjmedia_vid_dev_factory *f,
                                        pjmedia_vid_dev_param *param,
                                        const pjmedia_vid_dev_cb *cb,
                                        void *user_data,
                                        pjmedia_vid_dev_stream **p_vid_strm);

static pj_status_t wingdi_stream_get_param(pjmedia_vid_dev_stream *strm,
                                           pjmedia_vid_dev_param *param);
static pj_status_t wingdi_stream_get_cap(pjmedia_vid_dev_stream *strm,
                                         pjmedia_vid_dev_cap cap,
                                         void *value);
static pj_status_t wingdi_stream_set_cap(pjmedia_vid_dev_stream *strm,
                                         pjmedia_vid_dev_cap cap,
                                         const void *value);
static pj_status_t wingdi_stream_put_frame(pjmedia_vid_dev_stream *strm,
                                           const pjmedia_frame *frame);
static pj_status_t wingdi_stream_start(pjmedia_vid_dev_stream *strm);
static pj_status_t wingdi_stream_stop(pjmedia_vid_dev_stream *strm);
static pj_status_t wingdi_stream_destroy(pjmedia_vid_dev_stream *strm);
static int         wingdi_render_thread(void *arg);

static pjmedia_vid_dev_factory_op factory_op =
{
    &wingdi_factory_init,
    &wingdi_factory_destroy,
    &wingdi_factory_get_dev_count,
    &wingdi_factory_get_dev_info,
    &wingdi_factory_default_param,
    &wingdi_factory_create_stream,
    &wingdi_factory_refresh
};

static pjmedia_vid_dev_stream_op stream_op =
{
    &wingdi_stream_get_param,
    &wingdi_stream_get_cap,
    &wingdi_stream_set_cap,
    &wingdi_stream_start,
    NULL,
    &wingdi_stream_put_frame,
    &wingdi_stream_stop,
    &wingdi_stream_destroy
};

static struct wingdi_fmt_info *get_format_info(pjmedia_format_id id)
{
    unsigned i;

    for (i = 0; i < PJ_ARRAY_SIZE(wingdi_fmts); ++i) {
        if (wingdi_fmts[i].fmt_id == id)
            return &wingdi_fmts[i];
    }

    return NULL;
}

static HWND hwnd_from_param(const pjmedia_vid_dev_hwnd *wnd)
{
    if (!wnd)
        return NULL;

    if (wnd->type == PJMEDIA_VID_DEV_HWND_TYPE_WINDOWS)
        return (HWND)wnd->info.win.hwnd;

    return (HWND)wnd->info.window;
}

static LONG_PTR window_style_from_flags(LONG_PTR style, unsigned flags)
{
    style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX);
    if (flags & PJMEDIA_VID_DEV_WND_BORDER)
        style |= WS_CAPTION;
    if (flags & PJMEDIA_VID_DEV_WND_RESIZABLE)
        style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
    return style;
}

static pj_status_t apply_window_flags(HWND hwnd, unsigned flags)
{
    LONG_PTR style;

    if (!hwnd)
        return PJ_EINVAL;

    SetLastError(0);
    style = GetWindowLongPtr(hwnd, GWL_STYLE);
    if (style == 0 && GetLastError() != 0)
        return PJMEDIA_EVID_SYSERR;

    SetLastError(0);
    if (SetWindowLongPtr(hwnd, GWL_STYLE,
                         window_style_from_flags(style, flags)) == 0 &&
        GetLastError() != 0)
    {
        return PJMEDIA_EVID_SYSERR;
    }

    if (!SetWindowPos(hwnd, NULL, 0, 0, 0, 0,
                      SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE |
                      SWP_NOACTIVATE | SWP_FRAMECHANGED))
    {
        return PJMEDIA_EVID_SYSERR;
    }

    return PJ_SUCCESS;
}

static LRESULT CALLBACK wingdi_wnd_proc(HWND hwnd, UINT msg,
                                        WPARAM wp, LPARAM lp)
{
    if (msg == WM_CLOSE) {
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

static pj_status_t ensure_wndclass(struct wingdi_factory *wf)
{
    WNDCLASSW wc;

    if (wf->wndclass_registered)
        return PJ_SUCCESS;

    pj_bzero(&wc, sizeof(wc));
    wc.lpfnWndProc = wingdi_wnd_proc;
    wc.hInstance = GetModuleHandle(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = WINGDI_CLASS_NAME;

    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return PJMEDIA_EVID_SYSERR;

    wf->wndclass_registered = PJ_TRUE;
    return PJ_SUCCESS;
}

pjmedia_vid_dev_factory* pjmedia_wingdi_factory(pj_pool_factory *pf)
{
    struct wingdi_factory *f;
    pj_pool_t *pool;

    pool = pj_pool_create(pf, "wingdi video", 4000, 4000, NULL);
    f = PJ_POOL_ZALLOC_T(pool, struct wingdi_factory);
    f->pf = pf;
    f->pool = pool;
    f->base.op = &factory_op;

    return &f->base;
}

static pj_status_t wingdi_factory_init(pjmedia_vid_dev_factory *f)
{
    struct wingdi_factory *wf = (struct wingdi_factory*)f;
    struct wingdi_dev_info *di;
    unsigned i;

    wf->dev_count = 1;
    wf->dev_info = (struct wingdi_dev_info*)
                   pj_pool_calloc(wf->pool, wf->dev_count,
                                  sizeof(struct wingdi_dev_info));

    di = &wf->dev_info[0];
    pj_bzero(di, sizeof(*di));
    pj_ansi_strxcpy(di->info.name, "Win32 GDI renderer",
                    sizeof(di->info.name));
    pj_ansi_strxcpy(di->info.driver, "WinGDI", sizeof(di->info.driver));
    di->info.dir = PJMEDIA_DIR_RENDER;
    di->info.has_callback = PJ_FALSE;
    di->info.caps = PJMEDIA_VID_DEV_CAP_FORMAT |
                    PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW |
                    PJMEDIA_VID_DEV_CAP_OUTPUT_POSITION |
                    PJMEDIA_VID_DEV_CAP_OUTPUT_RESIZE |
                    PJMEDIA_VID_DEV_CAP_OUTPUT_HIDE |
                    PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW_FLAGS |
                    PJMEDIA_VID_DEV_CAP_ORIENTATION;
    di->info.fmt_cnt = PJ_ARRAY_SIZE(wingdi_fmts);

    for (i = 0; i < di->info.fmt_cnt; ++i) {
        pjmedia_format_init_video(&di->info.fmt[i], wingdi_fmts[i].fmt_id,
                                  DEFAULT_WIDTH, DEFAULT_HEIGHT,
                                  DEFAULT_FPS, 1);
    }

    PJ_LOG(4, (THIS_FILE, "Win32 GDI renderer initialized"));
    return PJ_SUCCESS;
}

static pj_status_t wingdi_factory_destroy(pjmedia_vid_dev_factory *f)
{
    struct wingdi_factory *wf = (struct wingdi_factory*)f;
    pj_pool_t *pool = wf->pool;

    wf->pool = NULL;
    pj_pool_release(pool);
    return PJ_SUCCESS;
}

static pj_status_t wingdi_factory_refresh(pjmedia_vid_dev_factory *f)
{
    PJ_UNUSED_ARG(f);
    return PJ_SUCCESS;
}

static unsigned wingdi_factory_get_dev_count(pjmedia_vid_dev_factory *f)
{
    struct wingdi_factory *wf = (struct wingdi_factory*)f;
    return wf->dev_count;
}

static pj_status_t wingdi_factory_get_dev_info(pjmedia_vid_dev_factory *f,
                                               unsigned index,
                                               pjmedia_vid_dev_info *info)
{
    struct wingdi_factory *wf = (struct wingdi_factory*)f;

    PJ_ASSERT_RETURN(index < wf->dev_count, PJMEDIA_EVID_INVDEV);
    pj_memcpy(info, &wf->dev_info[index].info, sizeof(*info));
    return PJ_SUCCESS;
}

static pj_status_t wingdi_factory_default_param(pj_pool_t *pool,
                                                pjmedia_vid_dev_factory *f,
                                                unsigned index,
                                                pjmedia_vid_dev_param *param)
{
    struct wingdi_factory *wf = (struct wingdi_factory*)f;
    struct wingdi_dev_info *di = &wf->dev_info[index];

    PJ_ASSERT_RETURN(index < wf->dev_count, PJMEDIA_EVID_INVDEV);
    PJ_UNUSED_ARG(pool);

    pj_bzero(param, sizeof(*param));
    param->dir = PJMEDIA_DIR_RENDER;
    param->rend_id = index;
    param->cap_id = PJMEDIA_VID_INVALID_DEV;
    param->flags = PJMEDIA_VID_DEV_CAP_FORMAT |
                   PJMEDIA_VID_DEV_CAP_ORIENTATION;
    param->fmt.type = PJMEDIA_TYPE_VIDEO;
    param->clock_rate = DEFAULT_CLOCK_RATE;
    param->orient = PJMEDIA_ORIENT_NATURAL;
    pj_memcpy(&param->fmt, &di->info.fmt[0], sizeof(param->fmt));

    return PJ_SUCCESS;
}

static pj_status_t create_or_attach_window(struct wingdi_factory *wf,
                                           struct wingdi_stream *strm)
{
    HWND hwnd = NULL;
    LONG_PTR style = WS_OVERLAPPEDWINDOW;

    if (strm->param.flags & PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW)
        hwnd = hwnd_from_param(&strm->param.window);

    if (hwnd) {
        strm->hwnd = hwnd;
        strm->owns_window = PJ_FALSE;
        if (strm->param.flags & PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW_FLAGS)
            return apply_window_flags(hwnd, strm->param.window_flags);
        return PJ_SUCCESS;
    }

    if (ensure_wndclass(wf) != PJ_SUCCESS)
        return PJMEDIA_EVID_SYSERR;

    if (strm->param.flags & PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW_FLAGS)
        style = window_style_from_flags(style, strm->param.window_flags);

    strm->hwnd = CreateWindowExW(0, WINGDI_CLASS_NAME, L"pjmedia WinGDI video",
                                 (DWORD)style,
                                 CW_USEDEFAULT, CW_USEDEFAULT,
                                 strm->param.disp_size.w,
                                 strm->param.disp_size.h,
                                 NULL, NULL, GetModuleHandle(NULL), NULL);
    if (!strm->hwnd)
        return PJMEDIA_EVID_SYSERR;

    strm->owns_window = PJ_TRUE;
    if (!((strm->param.flags & PJMEDIA_VID_DEV_CAP_OUTPUT_HIDE) &&
          strm->param.window_hide))
    {
        ShowWindow(strm->hwnd, SW_SHOWNORMAL);
    }

    return PJ_SUCCESS;
}

static pj_status_t setup_render_format(struct wingdi_stream *strm,
                                       pjmedia_format *fmt)
{
    struct wingdi_fmt_info *fmt_info;
    const pjmedia_video_format_info *vfi;
    pjmedia_video_format_detail *vfd;
    pjmedia_video_apply_fmt_param vafp;
    pjmedia_rect_size src_size;
    pjmedia_rect_size disp_size = strm->param.disp_size;
    pj_uint8_t *rgb_buf = strm->rgb_buf;
    pj_uint8_t *pending_buf = strm->pending_buf;
    pj_uint8_t *render_buf = strm->render_buf;
    pj_pool_t *new_buffer_pool = NULL;
    pj_pool_t *old_buffer_pool;
    pj_size_t rgb_buf_size;
    pj_size_t i420_buf_size;
    pj_size_t rgb_buf_capacity = strm->rgb_buf_capacity;
    pj_size_t i420_buf_capacity = strm->i420_buf_capacity;

    fmt_info = get_format_info(fmt->id);
    vfi = pjmedia_get_video_format_info(pjmedia_video_format_mgr_instance(),
                                        fmt->id);
    if (!fmt_info || !vfi)
        return PJMEDIA_EVID_BADFORMAT;

    pj_bzero(&vafp, sizeof(vafp));
    vafp.size = fmt->det.vid.size;
    if (vfi->apply_fmt(vfi, &vafp) != PJ_SUCCESS)
        return PJMEDIA_EVID_BADFORMAT;

    vfd = pjmedia_format_get_video_format_detail(fmt, PJ_TRUE);
    src_size = vfd->size;
    if (src_size.w == 0 || src_size.h == 0)
        return PJMEDIA_EVID_BADFORMAT;

    if (disp_size.w == 0)
        disp_size.w = src_size.w;
    if (disp_size.h == 0)
        disp_size.h = src_size.h;

    rgb_buf_size = (pj_size_t)src_size.w * src_size.h * 4;
    i420_buf_size = vafp.framebytes;

    if (rgb_buf_size > rgb_buf_capacity ||
        i420_buf_size > i420_buf_capacity)
    {
        if (rgb_buf_size > rgb_buf_capacity)
            rgb_buf_capacity = rgb_buf_size;
        if (i420_buf_size > i420_buf_capacity)
            i420_buf_capacity = i420_buf_size;

        new_buffer_pool = pj_pool_create(strm->pf, "wingdi-buf",
                                         4096, 4096, NULL);
        if (!new_buffer_pool)
            return PJ_ENOMEM;

        rgb_buf = (pj_uint8_t*)pj_pool_alloc(new_buffer_pool,
                                              rgb_buf_capacity);
        pending_buf = (pj_uint8_t*)pj_pool_alloc(new_buffer_pool,
                                                  i420_buf_capacity);
        render_buf = (pj_uint8_t*)pj_pool_alloc(new_buffer_pool,
                                                 i420_buf_capacity);
        if (!rgb_buf || !pending_buf || !render_buf) {
            pj_pool_release(new_buffer_pool);
            return PJ_ENOMEM;
        }
    }

    pj_bzero(&strm->bmi, sizeof(strm->bmi));
    strm->bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    strm->bmi.bmiHeader.biWidth = (LONG)src_size.w;
    strm->bmi.bmiHeader.biHeight = -(LONG)src_size.h;
    strm->bmi.bmiHeader.biPlanes = 1;
    strm->bmi.bmiHeader.biBitCount = (WORD)fmt_info->bit_count;
    strm->bmi.bmiHeader.biCompression = BI_RGB;
    strm->bmi.bmiHeader.biSizeImage = (DWORD)rgb_buf_size;

    strm->vfi = vfi;
    strm->vafp = vafp;
    strm->src_size = src_size;
    strm->param.disp_size = disp_size;
    old_buffer_pool = strm->buffer_pool;
    if (new_buffer_pool)
        strm->buffer_pool = new_buffer_pool;
    strm->rgb_buf = rgb_buf;
    strm->rgb_buf_size = rgb_buf_size;
    strm->rgb_buf_capacity = rgb_buf_capacity;
    strm->pending_buf = pending_buf;
    strm->render_buf = render_buf;
    strm->i420_buf_size = i420_buf_size;
    strm->i420_buf_capacity = i420_buf_capacity;
    strm->pending_size = 0;
    strm->frame_pending = PJ_FALSE;
    strm->redraw_pending = PJ_FALSE;
    strm->render_buf_valid = PJ_FALSE;
    ++strm->format_generation;

    if (new_buffer_pool && old_buffer_pool)
        pj_pool_release(old_buffer_pool);

    return PJ_SUCCESS;
}

static pj_status_t wingdi_factory_create_stream(
                                        pjmedia_vid_dev_factory *f,
                                        pjmedia_vid_dev_param *param,
                                        const pjmedia_vid_dev_cb *cb,
                                        void *user_data,
                                        pjmedia_vid_dev_stream **p_vid_strm)
{
    struct wingdi_factory *wf = (struct wingdi_factory*)f;
    pj_pool_t *pool;
    struct wingdi_stream *strm;
    pj_status_t status;

    PJ_ASSERT_RETURN(param->dir == PJMEDIA_DIR_RENDER, PJ_EINVAL);

    pool = pj_pool_create(wf->pf, "wingdi-dev", 1000, 1000, NULL);
    PJ_ASSERT_RETURN(pool != NULL, PJ_ENOMEM);

    strm = PJ_POOL_ZALLOC_T(pool, struct wingdi_stream);
    pj_memcpy(&strm->param, param, sizeof(*param));
    if ((strm->param.flags & PJMEDIA_VID_DEV_CAP_ORIENTATION) &&
        strm->param.orient != PJMEDIA_ORIENT_NATURAL &&
        strm->param.orient != PJMEDIA_ORIENT_ROTATE_180DEG)
    {
        status = PJMEDIA_EVID_INVCAP;
        goto on_error;
    }
    if (!(strm->param.flags & PJMEDIA_VID_DEV_CAP_ORIENTATION))
        strm->param.orient = PJMEDIA_ORIENT_NATURAL;
    if (cb)
        pj_memcpy(&strm->vid_cb, cb, sizeof(*cb));
    strm->pool = pool;
    strm->pf = wf->pf;
    strm->user_data = user_data;

    status = pj_mutex_create_recursive(pool, "wingdi-dev", &strm->mutex);
    if (status != PJ_SUCCESS)
        goto on_error;

    status = pj_mutex_create_recursive(pool, "wingdi-render",
                                       &strm->render_mutex);
    if (status != PJ_SUCCESS)
        goto on_error;

    status = pj_event_create(pool, "wingdi-frame", PJ_FALSE, PJ_FALSE,
                             &strm->frame_event);
    if (status != PJ_SUCCESS)
        goto on_error;

    status = setup_render_format(strm, &strm->param.fmt);
    if (status != PJ_SUCCESS)
        goto on_error;

    status = create_or_attach_window(wf, strm);
    if (status != PJ_SUCCESS)
        goto on_error;

    strm->idle_brush = CreateSolidBrush(WINGDI_IDLE_COLOR);
    if (!strm->idle_brush) {
        status = PJMEDIA_EVID_SYSERR;
        goto on_error;
    }

    status = pj_thread_create(pool, "wingdi-render", &wingdi_render_thread,
                              strm, 0, 0, &strm->render_thread);
    if (status != PJ_SUCCESS)
        goto on_error;

    strm->base.op = &stream_op;
    *p_vid_strm = &strm->base;
    return PJ_SUCCESS;

on_error:
    strm->is_quitting = PJ_TRUE;
    if (strm->frame_event)
        pj_event_set(strm->frame_event);
    if (strm->render_thread) {
        pj_thread_join(strm->render_thread);
        pj_thread_destroy(strm->render_thread);
    }
    if (strm->hwnd && strm->owns_window)
        DestroyWindow(strm->hwnd);
    if (strm->idle_brush)
        DeleteObject(strm->idle_brush);
    if (strm->frame_event)
        pj_event_destroy(strm->frame_event);
    if (strm->render_mutex)
        pj_mutex_destroy(strm->render_mutex);
    if (strm->mutex)
        pj_mutex_destroy(strm->mutex);
    if (strm->buffer_pool)
        pj_pool_release(strm->buffer_pool);
    pj_pool_release(pool);
    return status;
}

static pj_status_t wingdi_stream_get_param(pjmedia_vid_dev_stream *s,
                                           pjmedia_vid_dev_param *pi)
{
    struct wingdi_stream *strm = (struct wingdi_stream*)s;

    PJ_ASSERT_RETURN(strm && pi, PJ_EINVAL);

    pj_mutex_lock(strm->mutex);
    pj_memcpy(pi, &strm->param, sizeof(*pi));
    if (strm->hwnd) {
        pi->flags |= PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW;
        pi->window.type = PJMEDIA_VID_DEV_HWND_TYPE_WINDOWS;
        pi->window.info.win.hwnd = strm->hwnd;
    }
    pj_mutex_unlock(strm->mutex);

    return PJ_SUCCESS;
}

static pj_status_t wingdi_stream_get_cap(pjmedia_vid_dev_stream *s,
                                         pjmedia_vid_dev_cap cap,
                                         void *pval)
{
    struct wingdi_stream *strm = (struct wingdi_stream*)s;
    pj_status_t status = PJ_SUCCESS;

    PJ_ASSERT_RETURN(strm && pval, PJ_EINVAL);

    pj_mutex_lock(strm->mutex);
    pj_mutex_lock(strm->render_mutex);
    switch (cap) {
    case PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW:
        ((pjmedia_vid_dev_hwnd*)pval)->type = PJMEDIA_VID_DEV_HWND_TYPE_WINDOWS;
        ((pjmedia_vid_dev_hwnd*)pval)->info.win.hwnd = strm->hwnd;
        break;
    case PJMEDIA_VID_DEV_CAP_OUTPUT_POSITION:
    {
        RECT rc;
        GetWindowRect(strm->hwnd, &rc);
        ((pjmedia_coord*)pval)->x = rc.left;
        ((pjmedia_coord*)pval)->y = rc.top;
        break;
    }
    case PJMEDIA_VID_DEV_CAP_OUTPUT_RESIZE:
    {
        RECT rc;
        GetClientRect(strm->hwnd, &rc);
        ((pjmedia_rect_size*)pval)->w = rc.right - rc.left;
        ((pjmedia_rect_size*)pval)->h = rc.bottom - rc.top;
        break;
    }
    case PJMEDIA_VID_DEV_CAP_OUTPUT_HIDE:
        *((pj_bool_t*)pval) = IsWindowVisible(strm->hwnd) ? PJ_FALSE : PJ_TRUE;
        break;
    case PJMEDIA_VID_DEV_CAP_ORIENTATION:
        *((pjmedia_orient*)pval) = strm->param.orient;
        break;
    case PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW_FLAGS:
    {
        LONG_PTR style = GetWindowLongPtr(strm->hwnd, GWL_STYLE);
        unsigned *flags = (unsigned*)pval;
        *flags = 0;
        if (style & WS_BORDER)
            *flags |= PJMEDIA_VID_DEV_WND_BORDER;
        if (style & WS_THICKFRAME)
            *flags |= PJMEDIA_VID_DEV_WND_RESIZABLE;
        break;
    }
    default:
        status = PJMEDIA_EVID_INVCAP;
        break;
    }
    pj_mutex_unlock(strm->render_mutex);
    pj_mutex_unlock(strm->mutex);

    return status;
}

static pj_status_t wingdi_stream_set_cap(pjmedia_vid_dev_stream *s,
                                         pjmedia_vid_dev_cap cap,
                                         const void *pval)
{
    struct wingdi_stream *strm = (struct wingdi_stream*)s;
    pj_status_t status = PJ_SUCCESS;

    PJ_ASSERT_RETURN(strm && pval, PJ_EINVAL);

    pj_mutex_lock(strm->mutex);
    pj_mutex_lock(strm->render_mutex);
    switch (cap) {
    case PJMEDIA_VID_DEV_CAP_OUTPUT_POSITION:
        SetWindowPos(strm->hwnd, NULL, ((const pjmedia_coord*)pval)->x,
                     ((const pjmedia_coord*)pval)->y, 0, 0,
                     SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
        break;
    case PJMEDIA_VID_DEV_CAP_OUTPUT_HIDE:
        ShowWindow(strm->hwnd, *((const pj_bool_t*)pval) ? SW_HIDE : SW_SHOW);
        strm->param.window_hide = *((const pj_bool_t*)pval);
        strm->param.flags |= PJMEDIA_VID_DEV_CAP_OUTPUT_HIDE;
        break;
    case PJMEDIA_VID_DEV_CAP_OUTPUT_RESIZE:
        strm->param.disp_size = *((const pjmedia_rect_size*)pval);
        SetWindowPos(strm->hwnd, NULL, 0, 0,
                     strm->param.disp_size.w, strm->param.disp_size.h,
                     SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
        break;
    case PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW_FLAGS:
        status = apply_window_flags(strm->hwnd,
                                    *((const unsigned*)pval));
        if (status == PJ_SUCCESS) {
            strm->param.window_flags = *((const unsigned*)pval);
            strm->param.flags |= PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW_FLAGS;
        }
        break;
    case PJMEDIA_VID_DEV_CAP_ORIENTATION:
    {
        pjmedia_orient orient = *((const pjmedia_orient*)pval);
        if (orient != PJMEDIA_ORIENT_NATURAL &&
            orient != PJMEDIA_ORIENT_ROTATE_180DEG)
        {
            status = PJMEDIA_EVID_INVCAP;
            break;
        }
        strm->param.orient = orient;
        strm->param.flags |= PJMEDIA_VID_DEV_CAP_ORIENTATION;
        break;
    }
    case PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW:
    {
        HWND new_hwnd = hwnd_from_param((const pjmedia_vid_dev_hwnd*)pval);
        if (!new_hwnd) {
            status = PJ_EINVAL;
            break;
        }
        if (strm->hwnd && strm->owns_window)
            DestroyWindow(strm->hwnd);
        strm->hwnd = new_hwnd;
        strm->owns_window = PJ_FALSE;
        pj_memcpy(&strm->param.window, pval, sizeof(strm->param.window));
        strm->param.flags |= PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW;
        if (strm->param.flags & PJMEDIA_VID_DEV_CAP_OUTPUT_WINDOW_FLAGS)
            status = apply_window_flags(strm->hwnd,
                                        strm->param.window_flags);
        break;
    }
    case PJMEDIA_VID_DEV_CAP_FORMAT:
    {
        status = setup_render_format(strm, (pjmedia_format*)pval);
        if (status == PJ_SUCCESS)
            pjmedia_format_copy(&strm->param.fmt, (pjmedia_format*)pval);
        break;
    }
    default:
        status = PJMEDIA_EVID_INVCAP;
        break;
    }
    pj_mutex_unlock(strm->render_mutex);
    pj_mutex_unlock(strm->mutex);

    return status;
}

static pj_status_t render_frame(struct wingdi_stream *strm,
                                pj_uint8_t *frame_buf,
                                pj_size_t frame_size,
                                unsigned format_generation,
                                LONG stream_generation)
{
    pjmedia_video_apply_fmt_param vafp;
    HDC hdc;
    RECT rc;
    RECT band;
    int client_w, client_h;
    int dst_x, dst_y, dst_w, dst_h;
    int result;

    pj_mutex_lock(strm->render_mutex);
    if (stream_generation_read(strm) != stream_generation) {
        pj_mutex_unlock(strm->render_mutex);
        return PJ_SUCCESS;
    }
    if (!strm->hwnd || format_generation != strm->format_generation) {
        pj_mutex_unlock(strm->render_mutex);
        return PJ_SUCCESS;
    }
    if (frame_size < strm->vafp.framebytes) {
        pj_mutex_unlock(strm->render_mutex);
        return PJ_ETOOSMALL;
    }

    vafp = strm->vafp;
    vafp.buffer = frame_buf;
    if (strm->vfi->apply_fmt(strm->vfi, &vafp) != PJ_SUCCESS) {
        pj_mutex_unlock(strm->render_mutex);
        return PJMEDIA_EVID_BADFORMAT;
    }

    if (I420ToARGB(vafp.planes[0], vafp.strides[0],
                   vafp.planes[1], vafp.strides[1],
                   vafp.planes[2], vafp.strides[2],
                   strm->rgb_buf, strm->src_size.w * 4,
                   strm->src_size.w, strm->src_size.h) != 0)
    {
        pj_mutex_unlock(strm->render_mutex);
        return PJMEDIA_EVID_ERR;
    }

    hdc = GetDC(strm->hwnd);
    if (!hdc) {
        pj_mutex_unlock(strm->render_mutex);
        return PJMEDIA_EVID_SYSERR;
    }

    GetClientRect(strm->hwnd, &rc);
    client_w = rc.right - rc.left;
    client_h = rc.bottom - rc.top;
    if (client_w <= 0 || client_h <= 0) {
        ReleaseDC(strm->hwnd, hdc);
        pj_mutex_unlock(strm->render_mutex);
        return PJ_SUCCESS;
    }

    if ((pj_int64_t)client_w * strm->src_size.h <=
        (pj_int64_t)client_h * strm->src_size.w)
    {
        dst_w = client_w;
        dst_h = (int)((pj_int64_t)client_w * strm->src_size.h /
                      strm->src_size.w);
    } else {
        dst_h = client_h;
        dst_w = (int)((pj_int64_t)client_h * strm->src_size.w /
                      strm->src_size.h);
    }
    if (dst_w < 1)
        dst_w = 1;
    if (dst_h < 1)
        dst_h = 1;
    dst_x = (client_w - dst_w) / 2;
    dst_y = (client_h - dst_h) / 2;

    if (dst_y > 0) {
        band.left = 0;
        band.top = 0;
        band.right = client_w;
        band.bottom = dst_y;
        FillRect(hdc, &band, strm->idle_brush);
        band.top = dst_y + dst_h;
        band.bottom = client_h;
        FillRect(hdc, &band, strm->idle_brush);
    }
    if (dst_x > 0) {
        band.left = 0;
        band.top = 0;
        band.right = dst_x;
        band.bottom = client_h;
        FillRect(hdc, &band, strm->idle_brush);
        band.left = dst_x + dst_w;
        band.right = client_w;
        FillRect(hdc, &band, strm->idle_brush);
    }

    /*
     * The default stretch mode of a window DC is not guaranteed to be
     * suitable for color images. In particular, BLACKONWHITE/WHITEONBLACK
     * use logical pixel combinations while shrinking and can produce severe
     * color artifacts. COLORONCOLOR performs deterministic pixel deletion.
     */
    SetStretchBltMode(hdc, COLORONCOLOR);
    if (strm->param.orient == PJMEDIA_ORIENT_ROTATE_180DEG) {
        dst_x += dst_w;
        dst_w = -dst_w;
    }
    result = StretchDIBits(hdc, dst_x, dst_y, dst_w, dst_h,
                           0, 0, strm->src_size.w, strm->src_size.h,
                           strm->rgb_buf, &strm->bmi, DIB_RGB_COLORS,
                           SRCCOPY);
    ReleaseDC(strm->hwnd, hdc);
    pj_mutex_unlock(strm->render_mutex);

    return (result == GDI_ERROR) ? PJMEDIA_EVID_SYSERR : PJ_SUCCESS;
}

/* render_mutex must be held by the caller. */
static pj_status_t fill_render_window(struct wingdi_stream *strm)
{
    HDC hdc;
    RECT rc;
    int result;

    if (!strm->hwnd)
        return PJ_EINVALIDOP;

    hdc = GetDC(strm->hwnd);
    if (!hdc)
        return PJMEDIA_EVID_SYSERR;

    if (!GetClientRect(strm->hwnd, &rc)) {
        ReleaseDC(strm->hwnd, hdc);
        return PJMEDIA_EVID_SYSERR;
    }

    result = FillRect(hdc, &rc, strm->idle_brush);
    ReleaseDC(strm->hwnd, hdc);

    return result ? PJ_SUCCESS : PJMEDIA_EVID_SYSERR;
}

static int wingdi_render_thread(void *arg)
{
    struct wingdi_stream *strm = (struct wingdi_stream*)arg;

    for (;;) {
        pj_status_t status = pj_event_wait(strm->frame_event);
        if (status != PJ_SUCCESS)
            break;

        for (;;) {
            pj_uint8_t *frame_buf;
            pj_size_t frame_size;
            unsigned format_generation;
            LONG stream_generation;
            pj_bool_t redraw_frame = PJ_FALSE;

            pj_mutex_lock(strm->mutex);
            if (strm->is_quitting) {
                pj_mutex_unlock(strm->mutex);
                return 0;
            }
            if (!strm->is_running ||
                (!strm->frame_pending && !strm->redraw_pending))
            {
                pj_mutex_unlock(strm->mutex);
                break;
            }

            if (strm->frame_pending) {
                frame_buf = strm->render_buf;
                strm->render_buf = strm->pending_buf;
                strm->pending_buf = frame_buf;
                frame_buf = strm->render_buf;
                frame_size = strm->pending_size;
                format_generation = strm->pending_generation;
                strm->frame_pending = PJ_FALSE;
                strm->redraw_pending = PJ_FALSE;
                strm->render_buf_valid = PJ_FALSE;
            } else if (strm->render_buf_valid) {
                redraw_frame = PJ_TRUE;
                frame_buf = strm->render_buf;
                frame_size = strm->i420_buf_size;
                format_generation = strm->render_generation;
                strm->redraw_pending = PJ_FALSE;
            } else {
                strm->redraw_pending = PJ_FALSE;
                pj_mutex_unlock(strm->mutex);
                break;
            }
            stream_generation = stream_generation_read(strm);
            pj_mutex_unlock(strm->mutex);

            status = render_frame(strm, frame_buf, frame_size,
                                  format_generation, stream_generation);
            if (status == PJ_SUCCESS && !redraw_frame) {
                pj_mutex_lock(strm->mutex);
                if (strm->is_running &&
                    format_generation == strm->format_generation &&
                    stream_generation_read(strm) == stream_generation)
                {
                    strm->render_generation = format_generation;
                    strm->render_buf_valid = PJ_TRUE;
                }
                pj_mutex_unlock(strm->mutex);
            }
            if (status != PJ_SUCCESS) {
                PJ_PERROR(4, (THIS_FILE, status,
                              "Asynchronous WinGDI rendering failed"));
            }
        }
    }

    return 0;
}

static pj_status_t wingdi_stream_put_frame(pjmedia_vid_dev_stream *s,
                                           const pjmedia_frame *frame)
{
    struct wingdi_stream *strm = (struct wingdi_stream*)s;
    pj_status_t status;

    PJ_ASSERT_RETURN(strm && frame, PJ_EINVAL);

    if (frame->size == 0 || frame->buf == NULL) {
        pj_bool_t request_redraw = PJ_FALSE;

        pj_mutex_lock(strm->mutex);
        strm->last_ts.u64 = frame->timestamp.u64;
        if (!strm->is_running || strm->is_quitting) {
            pj_mutex_unlock(strm->mutex);
            return PJ_EINVALIDOP;
        }
        if (!strm->frame_pending && strm->render_buf_valid) {
            strm->redraw_pending = PJ_TRUE;
            request_redraw = PJ_TRUE;
        }
        pj_mutex_unlock(strm->mutex);
        return request_redraw ? pj_event_set(strm->frame_event) : PJ_SUCCESS;
    }

    pj_mutex_lock(strm->mutex);
    if (!strm->is_running || strm->is_quitting) {
        pj_mutex_unlock(strm->mutex);
        return PJ_EINVALIDOP;
    }
    if (frame->size < strm->i420_buf_size) {
        pj_mutex_unlock(strm->mutex);
        return PJ_ETOOSMALL;
    }

    pj_memcpy(strm->pending_buf, frame->buf, strm->i420_buf_size);
    strm->pending_size = strm->i420_buf_size;
    strm->pending_generation = strm->format_generation;
    strm->frame_pending = PJ_TRUE;
    strm->redraw_pending = PJ_FALSE;
    strm->is_blank = PJ_FALSE;
    strm->last_ts.u64 = frame->timestamp.u64;
    pj_mutex_unlock(strm->mutex);

    status = pj_event_set(strm->frame_event);
    return status;
}

static pj_status_t wingdi_stream_start(pjmedia_vid_dev_stream *s)
{
    struct wingdi_stream *strm = (struct wingdi_stream*)s;

    PJ_LOG(4, (THIS_FILE, "Starting Win32 GDI video stream"));
    pj_mutex_lock(strm->mutex);
    strm->is_running = PJ_TRUE;
    pj_mutex_unlock(strm->mutex);
    return PJ_SUCCESS;
}

static pj_status_t wingdi_stream_stop(pjmedia_vid_dev_stream *s)
{
    struct wingdi_stream *strm = (struct wingdi_stream*)s;
    pj_status_t status;

    PJ_LOG(4, (THIS_FILE, "Stopping Win32 GDI video stream"));
    pj_mutex_lock(strm->mutex);
    InterlockedIncrement(&strm->stream_generation);
    strm->is_running = PJ_FALSE;
    strm->frame_pending = PJ_FALSE;
    strm->redraw_pending = PJ_FALSE;
    strm->render_buf_valid = PJ_FALSE;
    pj_mutex_lock(strm->render_mutex);
    status = fill_render_window(strm);
    pj_mutex_unlock(strm->render_mutex);
    strm->is_blank = (status == PJ_SUCCESS);
    pj_mutex_unlock(strm->mutex);
    return status;
}

static pj_status_t wingdi_stream_destroy(pjmedia_vid_dev_stream *s)
{
    struct wingdi_stream *strm = (struct wingdi_stream*)s;
    pj_pool_t *pool;

    PJ_ASSERT_RETURN(strm != NULL, PJ_EINVAL);

    wingdi_stream_stop(s);
    pj_mutex_lock(strm->mutex);
    strm->is_quitting = PJ_TRUE;
    pj_mutex_unlock(strm->mutex);
    if (strm->frame_event)
        pj_event_set(strm->frame_event);
    if (strm->render_thread) {
        pj_thread_join(strm->render_thread);
        pj_thread_destroy(strm->render_thread);
        strm->render_thread = NULL;
    }

    pj_mutex_lock(strm->render_mutex);
    if (strm->hwnd && strm->owns_window)
        DestroyWindow(strm->hwnd);
    strm->hwnd = NULL;
    if (strm->idle_brush) {
        DeleteObject(strm->idle_brush);
        strm->idle_brush = NULL;
    }
    pj_mutex_unlock(strm->render_mutex);

    if (strm->frame_event) {
        pj_event_destroy(strm->frame_event);
        strm->frame_event = NULL;
    }
    if (strm->render_mutex) {
        pj_mutex_destroy(strm->render_mutex);
        strm->render_mutex = NULL;
    }
    if (strm->mutex) {
        pj_mutex_destroy(strm->mutex);
        strm->mutex = NULL;
    }
    if (strm->buffer_pool) {
        pj_pool_release(strm->buffer_pool);
        strm->buffer_pool = NULL;
    }

    pool = strm->pool;
    strm->pool = NULL;
    pj_pool_release(pool);

    return PJ_SUCCESS;
}

#endif  /* PJMEDIA_HAS_VIDEO && PJ_WIN32 && PJMEDIA_VIDEO_DEV_HAS_WINGDI */
