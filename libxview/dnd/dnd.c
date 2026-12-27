#ifndef lint
#ifdef sccs
static char     sccsid[] = "@(#)dnd.c 1.30 93/06/28 DRA: $Id: dnd.c,v 4.74 2026/12/26 18:38:33 dra Exp $ ";
#endif
#endif

/*
 *      (c) Copyright 1990 Sun Microsystems, Inc. Sun design patents
 *      pending in the U.S. and foreign countries. See LEGAL NOTICE
 *      file for terms of the license.
 */

#include <stdio.h>
#include <errno.h>
#include <time.h>
#include <sys/time.h>
#include <xview/xview.h>
#include <xview/cursor.h>
#include <xview/dragdrop.h>
#include <xview/pkg.h>
#include <xview/attr.h>
#include <xview/window.h>
#include <xview_private/dndimpl.h>
#include <xview_private/windowimpl.h>
#include <xview_private/win_info.h>
#include <xview_private/sel_impl.h>
#include <xview_private/svr_impl.h>
#include <xview/win_notify.h>
#include <sys/utsname.h>
#include <X11/Xproto.h>

#define DND_PRIVATE(dnd_public) XV_PRIVATE(Dnd_info, Xv_dnd_struct, dnd_public)
#define DND_PUBLIC(dnd)         XV_PUBLIC(dnd)

#define DND_POINT_IN_RECT(r, xx, yy) \
			((xx) >= (r)->x && (yy) >= (r)->y && \
	  		(xx) < (r)->x+(r)->w && (yy) < (r)->y+(r)->h)

#define DND_IS_TRANSIENT(event) (event->ie_xevent->xclient.data.l[4] & \
				 DND_TRANSIENT_FLAG)

#define DND_NO_SITE	-1

		/* Index into atom array */
typedef enum {
	TRIGGER,
	PREVIEW,
	ACK,
	WMSTATE,
	INTEREST,
	STRING,
	FILE_NAME,
	CALENDAR,
	PIXMAP,
	NOTIFY,
	XdndAware,
	XdndSelection,
	XdndEnter,
	XdndLeave,
	XdndPosition,
	XdndDrop,
	XdndFinished,
	XdndStatus,
	XdndActionCopy,
	XdndActionMove,
	XdndActionLink,
	XdndActionAsk,
	XdndActionPrivate,
	XdndTypeList,
	XdndActionList,
	XdndActionDescription,
	__NUM_ATOMS
} xa_index_t;

#  define MAXTARGETS 20
#define ALL_DATAFLAGS (DND_ACCEPT_STRING | DND_ACCEPT_FILE | DND_ACCEPT_CALENDAR | DND_ACCEPT_PIXMAP)

typedef enum {
    Dnd_Trigger_Remote,
    Dnd_Trigger_Local,
    Dnd_Preview
} DndMsgType;

typedef struct dndrect {
    int		x, y;
    unsigned    w, h;
} DndRect;

typedef struct dnd_site_desc {
    Window	 window;
    long	 site_id;
    unsigned int nrects;
    DndRect	*rect;
    unsigned long flags;
} Dnd_site_desc;

typedef struct dndWaitEvent {
    Window 	window;
    int 	eventType;
    Atom	target;
} DnDWaitEvent;

typedef struct dnd_site_rects {
    long	screen_number;
    long	site_id;
    long	window;
    long	x, y;
    long	w, h;
    long	flags;
} DndSiteRects;

typedef struct dnd_info {
    Dnd			 public_self;
    Xv_window		 parent;
    DndDragType		 type;
    Atom		 atom[__NUM_ATOMS];
    Xv_opaque		 cursor;
    Cursor		 xCursor;
    Xv_opaque		 affCursor;
    Cursor		 affXCursor;
    Xv_opaque		 rejectCursor;
    Cursor		 rejectXCursor;
    short		 transientSel;
    int			 drop_target_x;
    int			 drop_target_y;
    Dnd_site_desc   	 dropSite;
    struct timeval	 timeout;
    DndSiteRects	*siteRects;
    unsigned int	 numSites;
	int              rects_contain_xdnd;
    int			 lastSiteIndex;
    int			 eventSiteIndex;
	Atom         *basic_data_atoms;
	int           num_bda;
	int current_senderflags;
    /* DND_HACK begin */
    short		 is_old;
    /* DND_HACK end */
    Window               lastRootWindow;
    int                  screenNumber;

	Atom targetlist[MAXTARGETS];
	int numtargets;
#ifdef NO_XDND
#else /* NO_XDND */

	Selection_owner xdnd_owner;
	Window last_xdnd_toplevel;
	int xdnd_used_version;
	char xdnd_last_status_was_accept;
	char was_xterm;
#endif /* NO_XDND */
} Dnd_info;

/* trace level: */
#define TLXDND 411

static int dnd_key = 0, dnd_is_xdnd_key, dnd_transient_key;


#define MYATOM(name)	(Atom)xv_get(server, SERVER_ATOM, name)
#define POINT_IN_SITE(sr, px, py) \
			((px) >= (sr).x && (py) >= (sr).y && \
			 (px) < (sr).x+(sr).w && (py) < (sr).y+(sr).h)
#define SCREENS_MATCH(dnd, i) \
			(dnd->siteRects[i].screen_number == dnd->screenNumber)

static int sendEventError;
static XErrorHandler old_handler;

static int sendEventErrorHandler(Display *dpy, XErrorEvent *error)
{
	if (error->request_code == X_SendEvent) {
		sendEventError = True;
		return 0;
	}
	return (*old_handler) (dpy, error);
}

int debug_DND = -1;

Pkg_private int DndSendEvent(Display *dpy, XEvent *event, const char *nam)
{
    Status status;

	if (debug_DND < 0) {
		char *envdnddeb = getenv("XVDND_DEBUG");

		if (envdnddeb && *envdnddeb) debug_DND = atoi(envdnddeb);
		else debug_DND = 0;
	}
    sendEventError = False;
    old_handler = XSetErrorHandler(sendEventErrorHandler);

    status = XSendEvent(dpy, event->xany.window, False, NoEventMask, event);
    (void) XSetErrorHandler(old_handler);

    if (status && ! sendEventError) return DND_SUCCEEDED;
    
    return DND_ERROR;
}

static void note_dsdm_reply(Selection_requestor sr, Atom target, Atom type,
					Xv_opaque value, unsigned long length, int format)
{
	Xv_window win = xv_get(sr, XV_OWNER);
	Xv_server srv = XV_SERVER_FROM_WINDOW(win);
	Dnd_info *dnd = (Dnd_info *)xv_get(sr, XV_KEY_DATA, dnd_key);

	if (target == xv_get(srv, SERVER_ATOM, "MULTIPLE")) {
		dnd->eventSiteIndex = DND_NO_SITE;
		dnd->siteRects = NULL;
		return;
	}

	if (target == xv_get(srv, SERVER_ATOM, "_SUN_DRAGDROP_SITE_RECTS")) {
		dnd->eventSiteIndex = DND_NO_SITE;
		if (length == SEL_ERROR) {
			dnd->siteRects = NULL;
			return;
		}
		dnd->numSites = length / (sizeof(DndSiteRects) / sizeof(long));
		dnd->lastSiteIndex = DND_NO_SITE;
		dnd->siteRects = (DndSiteRects *)value;
		return;
	}
	if (target == xv_get(srv, SERVER_ATOM, "_DRA_DRAGDROP_XDND_AWARE")) {
		if (length == SEL_ERROR) {
			dnd->siteRects = NULL;
			return;
		}
		dnd->rects_contain_xdnd = TRUE;
		xv_free(value);
	}
}

static int contact_dsdm(Dnd_info *dnd)
{
	unsigned long length;
	int format;
	struct timeval *time;
	Xv_window owner = xv_get(DND_PUBLIC(dnd), XV_OWNER);
	Xv_screen screen = XV_SCREEN_FROM_WINDOW(owner);
	Selection_requestor selreq = xv_get(screen, SCREEN_DSDM_REQUESTOR);

	dnd->rects_contain_xdnd = FALSE;
	xv_set(selreq,
				SEL_REPLY_PROC, note_dsdm_reply,
				XV_KEY_DATA, dnd_key, dnd,
				NULL);
	/* Set the time if we know what it is. */
	if ((time = (struct timeval *)xv_get(DND_PUBLIC(dnd), SEL_TIME)) != NULL)
		xv_set(selreq, SEL_TIME, time, NULL);

	if (dnd->siteRects) {
		xv_free(dnd->siteRects);
		dnd->siteRects = NULL;
	}

	/* A little history: our first "integration of Xdnd into XViewDnD" only
	 * had the _SUN_DRAGDROP_SITE_RECTS request which reported all the
	 * _SUN_DRAGDROP_INTEREST rectangles.
	 * So, we had to run through all those translate coordinates to  find
	 * out about XdndAware windows....
	 * I wanted to get rid of those many many round trips....
	 * So, I enabled the DSDM part of my olwm to recognize also XdndnAware
	 * toplevel windows and report them as if they were _SUN_DRAGDROP_INTEREST
	 * rectangles (with special flag values to distinguish them: see
	 * DND_XDND_AWARE).
	 *
	 * BUT - we had to make sure that olwm and the dragging client understand
	 * each other. So - we tell olwm that we can handle XdndAware rectangles
	 * by performing a MULTIPLE request for _DRA_DRAGDROP_XDND_AWARE and
	 * _SUN_DRAGDROP_SITE_RECTS. [[ A non xdnd aware xview application would
	 * request only _SUN_DRAGDROP_SITE_RECTS. ]]
	 * When olwm has a positive answer on both selection requests, we know
	 * the we get everything including XdndAware windows - no translate
	 * coordinates etc will be necessary....
	 * If olwm rejects the _DRA_DRAGDROP_XDND_AWARE, it shows that we have to
	 * take care of XdndAware ourselves.
	 */

	/* must be a multiple request! */
	xv_set(selreq, 
				SEL_TYPE_NAMES,
					"_DRA_DRAGDROP_XDND_AWARE",
					"_SUN_DRAGDROP_SITE_RECTS",
					NULL,
				NULL);

	/* the work will be done in the note_dsdm_reply */
	xv_get(selreq, SEL_DATA, &length, &format);

	if (!dnd->siteRects) return FALSE;

	return TRUE;
}

/* 
 * Determine what cursor to use, create one if none defined.  Return the XID.
 */
static XID get_cursor(Dnd_info *dnd)
{
	if (!dnd->xCursor && !dnd->cursor) {
		/* Actually, the CURSOR package has **no** find-method...
		 * and it's superclass GENERIC also has **no** find-method
		 * What happens here?
		 *
		 * It is just a simple xv_create...
		 */
		dnd->cursor = xv_find(dnd->parent, CURSOR,
			CURSOR_SRC_CHAR,(dnd->type==DND_MOVE)?OLC_MOVE_PTR
												:OLC_COPY_PTR,
			CURSOR_MASK_CHAR,(dnd->type==DND_MOVE)?OLC_MOVE_MASK_PTR
												:OLC_COPY_MASK_PTR,
			NULL);
		return ((XID) xv_get(dnd->cursor, XV_XID));
	}
	else if (dnd->cursor)
		return ((XID) xv_get(dnd->cursor, XV_XID));
	else
		return ((XID) dnd->xCursor);
}
static void UpdateGrabCursor( Dnd_info *dnd, int type, int rejected, Time t)
{
	Xv_Drawable_info *info;
	Cursor cursor;

	DRAWABLE_INFO_MACRO(dnd->parent, info);

	if (rejected) {
		if (dnd->rejectCursor)
			cursor = xv_get(dnd->rejectCursor, XV_XID);
		else if (dnd->rejectXCursor)
			cursor = dnd->rejectXCursor;
		else {
			/* we have no reject cursor - but are still over a drop site */
			if (dnd->affCursor)
				cursor = xv_get(dnd->affCursor, XV_XID);
			else if (dnd->affXCursor)
				cursor = dnd->affXCursor;
			else
				return;
		}
	}
	else {
		/* If no cursor, then jump out */
		if (dnd->affCursor)
			cursor = xv_get(dnd->affCursor, XV_XID);
		else if (dnd->affXCursor)
			cursor = dnd->affXCursor;
		else
			return;
	}

	if (type == EnterNotify)
		XChangeActivePointerGrab(xv_display(info),
				(int)(ButtonMotionMask | ButtonReleaseMask),
				cursor, t);
	else
		XChangeActivePointerGrab(xv_display(info),
				(int)(ButtonMotionMask | ButtonReleaseMask),
				get_cursor(dnd), t);
}

#ifdef NO_XDND
#else /* NO_XDND */
static void send_xdnd_leave(Display *dpy, Window tgt, Dnd_info *dnd, Time t)
{
	XEvent cM;

	cM.xclient.type = ClientMessage;
	cM.xclient.display = dpy;
	cM.xclient.format = 32;
	cM.xclient.message_type = dnd->atom[XdndLeave];
	cM.xclient.window = tgt;
	cM.xclient.data.l[0] = (Window)xv_get(dnd->parent, XV_XID);
	cM.xclient.data.l[1] = 0;
	cM.xclient.data.l[2] = 0;
	cM.xclient.data.l[3] = 0;
	cM.xclient.data.l[4] = 0;

	SERVERTRACE((TLXDND, "sending XdndLeave to %lx\n\n", tgt));
	DndSendEvent(dpy, (XEvent *)&cM, "XdndLeave");
	UpdateGrabCursor(dnd, LeaveNotify, FALSE, t);
}

static void send_xdnd_position(Dnd_info *dnd, Window tgt, XMotionEvent *ev)
{
	XEvent cM;

	cM.xclient.type = ClientMessage;
	cM.xclient.display = ev->display;
	cM.xclient.format = 32;
	cM.xclient.message_type = dnd->atom[XdndPosition];
	cM.xclient.window = tgt;
	cM.xclient.data.l[0] = (Window)xv_get(dnd->parent, XV_XID);
	cM.xclient.data.l[1] = 0;
	cM.xclient.data.l[2] = (ev->x_root << 16) | ev->y_root;
	cM.xclient.data.l[3] = ev->time;
	cM.xclient.data.l[4] = ((dnd->type == DND_MOVE) ?
								dnd->atom[XdndActionMove] :
								dnd->atom[XdndActionCopy]);

	SERVERTRACE((TLXDND+15, "sending XdndPosition(time %ld) to %lx\n",
									ev->time, tgt));
	DndSendEvent(ev->display, &cM, "XdndPosition");
}

static void send_xdnd_enter(Dnd_info *dnd, Window tgt, XMotionEvent *ev,
				int tgts_vers)
{
	XEvent cM;
	int i;
	Xv_server srv = XV_SERVER_FROM_WINDOW(dnd->parent);
	Atom uri = (Atom)xv_get(srv, SERVER_ATOM, "text/uri-list");
	Atom fn = (Atom)xv_get(srv, SERVER_ATOM, "FILE_NAME");
	Atom txt = (Atom)xv_get(srv, SERVER_ATOM, "text/plain");

	dnd->xdnd_used_version = MIN(tgts_vers, XDND_MY_VERSION);

	/* send_preview enter */
	cM.xclient.type = ClientMessage;
	cM.xclient.display = ev->display;
	cM.xclient.format = 32;
	cM.xclient.message_type = dnd->atom[XdndEnter];
	cM.xclient.window = tgt;
	cM.xclient.data.l[0] = (Window)xv_get(dnd->parent, XV_XID);
	cM.xclient.data.l[1] = (dnd->xdnd_used_version << 24);

	/* at this level, we know of a few 'main drag types':
	 *  + a file drag
	 *  + a text drag
	 */
	for (i = 0; i < dnd->numtargets; i++) {
		if (dnd->targetlist[i] == uri
			|| dnd->targetlist[i] == fn)
		{
			/* it is a file drag */
			cM.xclient.data.l[2] = uri;
			/* let's simulate thunar: */
			cM.xclient.data.l[3] = None;
			cM.xclient.data.l[4] = None;
			/* let's simulate dolphin: */
/* 				cM.xclient.data.l[3] = xv_get(srv, SERVER_ATOM, */
/* 										"text/x-moz-url"); */
/* 				cM.xclient.data.l[4] = txt; */
			break;
		}
	}
	if (i >= dnd->numtargets) {
		/* no file drag */
		for (i = 0; i < dnd->numtargets; i++) {
			if (dnd->targetlist[i] == txt
				|| dnd->targetlist[i] == XA_STRING)
			{
				cM.xclient.data.l[2] = txt;
				cM.xclient.data.l[3] = XA_STRING;
				cM.xclient.data.l[4] = None;
				break;
			}
		}
	}
	if (i >= dnd->numtargets) {
		/* no file drag and no string drag */
		cM.xclient.data.l[2] = 0L;
		cM.xclient.data.l[3] = 0L;
		cM.xclient.data.l[4] = 0L;

		/* we should provide a XdndTypeList */
		cM.xclient.data.l[1] |= 1;
		XChangeProperty(ev->display,
				(Window)cM.xclient.data.l[0],
				dnd->atom[XdndTypeList], XA_ATOM, 32,
				PropModeReplace, (unsigned char *)dnd->targetlist,
				dnd->numtargets);
	}

	SERVERTRACE((TLXDND, "sending XdndEnter to %lx (%ld, %ld, %ld)\n",
			tgt, cM.xclient.data.l[2],
			cM.xclient.data.l[3], cM.xclient.data.l[4]));
	/* we assume 'accept' first */
	dnd->xdnd_last_status_was_accept = 1;
	DndSendEvent(ev->display, &cM, "XdndEnter");
	UpdateGrabCursor(dnd, EnterNotify, FALSE, ev->time);

	/* as the event is a XMotionEvent, we can send 
	 * a position message immediately
	 */
	send_xdnd_position(dnd, tgt, ev);
}

static void send_xdnd_drop(Dnd_info *dnd, Window tgt, XButtonEvent *xb)
{
	XEvent cM;

	/* An idiotic protocol really - they don't even send the drop
	 * position (although there is plenty of space in the Client message)
	 * the receiver is supposed to save the last XdndPosition message's
	 * information.
	 * We send a last (artificial) XdndPosition message with the 
	 * drop coordinates...
	 */
	send_xdnd_position(dnd, tgt, (XMotionEvent *)xb);

	cM.xclient.type = ClientMessage;
	cM.xclient.display = xb->display;
	cM.xclient.format = 32;
	cM.xclient.message_type = dnd->atom[XdndDrop];
	cM.xclient.window = tgt;
	cM.xclient.data.l[0] = (Window)xv_get(dnd->parent, XV_XID);
	cM.xclient.data.l[1] = 0;
	cM.xclient.data.l[2] = xb->time;
	cM.xclient.data.l[3] = 0;
	cM.xclient.data.l[4] = 0;

	SERVERTRACE((TLXDND, "sending XdndDrop to %lx\n", tgt));
	DndSendEvent(xb->display, &cM, "XdndDrop");
}

#endif /* NO_XDND */

static int local_preview(Xv_window eventObject, int subtype, XMotionEvent *ev,
						DndSiteRects *sit, XEvent *cM)
{
	Event event;
	long local_flags = DND_LOCAL;
	int xoff = 0, yoff = 0;

	event_init(&event);
	event_set_window(&event, eventObject);
	switch (subtype) {
		case EnterNotify: event_set_id(&event, LOC_WINENTER); break;
		case LeaveNotify: event_set_id(&event, LOC_WINEXIT); break;
		case MotionNotify: event_set_id(&event, LOC_DRAG); break;
	}
	event_set_action(&event, ACTION_DRAG_PREVIEW);

	/* 
	 * In older versions X TranslateCoordinates was used here.
	 */
	win_translate_to_screen(eventObject, 0, 0, &xoff, &yoff);

	event_set_x(&event, ev->x_root - xoff);
	event_set_y(&event, ev->y_root - yoff);

	event.ie_time.tv_sec = ((unsigned long)ev->time) / 1000;
	event.ie_time.tv_usec =
			(((unsigned long)ev->time) % 1000) * 1000;

	if (sit->flags & DND_FORWARDED_FLAG) local_flags |= DND_FORWARDED;

	event_set_flags(&event, local_flags);
	event_set_xevent(&event, cM);

	if (win_post_event(eventObject, &event, NOTIFY_IMMEDIATE)
			!= NOTIFY_OK)
		return (DND_ERROR);

	return DND_SUCCEEDED;
}

static int SendPreviewEvent(Dnd_info *dnd, DndSiteRects *sit, int subtype,
									XMotionEvent *ev)
{
	const char *debugname = 0;
	XEvent cM;

	cM.xclient.type = ClientMessage;
	cM.xclient.format = 32;
	cM.xclient.window = sit->window;
	cM.xclient.display = ev->display; /* important if we use it locally */
	if (sit->flags & DND_XDND_AWARE) {
		/* this is a DndSiteRect that has been constructed for a window
		 * that has a XdndAware property but no _SUN_DRAGDROP_INTEREST
		 */
		SERVERTRACE((TLXDND+15, "XDND preview to %lx\n", sit->window));
		switch (subtype) {
			case EnterNotify:
				{
					int targets_version = ((sit->flags >> 16) & 0xff);

					if (targets_version == 0) targets_version = XDND_MY_VERSION;

					send_xdnd_enter(dnd, (Window)sit->window, ev,
											targets_version);
				}
				break;
			case LeaveNotify:
				send_xdnd_leave(ev->display, (Window)sit->window,dnd, ev->time);
				break;
			case MotionNotify:
			default:
				send_xdnd_position(dnd, (Window)sit->window, ev);
				break;
		}
		return DND_SUCCEEDED;
	}
	else {
		Xv_Window eventObject = win_data(ev->display, (Window)sit->window);

		/* The original XView Dnd protocol had no information about
		 * the drag source in the preview client messages.
		 * Therefore, there was no way to establish a communication
		 * between the drag source and the preview receiver, 
		 * the main purpose of such a communication would be a
		 * 'rejection'. The field data.l[4] was taken by the
		 * DND_FORWARDED info, which takes only 1 bit.
		 *
		 * Now, I want to include the 'forwarded' situation into
		 * data.l[2] which contains the mouse position in the
		 * following way:
		 * 1111111111111111 1 111111111111111
		 * x_root (16 bits) ^ y_root (15 bits)
		 *                  |
		 *                  Forwarded
		 *
		 * When this has been thoroughly tested, the data.l[4] field
		 * can be used for the window ID of the drag source - 
		 * and we can (in analogy to Xdnd) provide a property with
		 * that TARGETS or similar....
		 * Reference (erfihlwebfrygjbv)
		 *
		 * However, if I send such a preview event to a client that
		 * is running against the 'standard' XView library, it will
		 * not understand.
		 * Our new XView4.0 clients set the bit
		 * DND_EXPECT_NEW_PREVIEW_EVENT in their drop sites - so we
		 * can recognize them.
		 */

		debugname = "_SUN_DRAGDROP_PREVIEW";
		cM.xclient.message_type = dnd->atom[PREVIEW];
		cM.xclient.data.l[0] = subtype;
		cM.xclient.data.l[1] = ev->time;
		cM.xclient.data.l[3] = sit->site_id;

		if (sit->flags & DND_EXPECT_NEW_PREVIEW_EVENT) {
			unsigned event_forwarded = 0;
			/* there is a new application that knows about
			 * the new preview event
			 */
			if (sit->flags & DND_FORWARDED_FLAG) {
				event_forwarded = 0x8000;
			}

			cM.xclient.data.l[2] = (ev->x_root << 16)
									| event_forwarded
									| ev->y_root;
			/* Reference (erfihlwebfrygjbv) */
			cM.xclient.data.l[4] = xv_get(dnd->parent, XV_XID);
		}
		else {
			/* there is an old application that expects the old
			 * preview events.
			 */
			cM.xclient.data.l[2] = (ev->x_root << 16) | ev->y_root;
			if (sit->flags & DND_FORWARDED_FLAG)
				cM.xclient.data.l[4] = DND_FORWARDED_FLAG;
			else
				cM.xclient.data.l[4] = 0;
		}

		if (eventObject) {
			return local_preview(eventObject, subtype, ev, sit, &cM);
		}
		return DndSendEvent(ev->display, &cM, debugname);
	}
}

static int ConstructSiteList(Display *dpy, Window dest_window, long *prop,
		Dnd_site_desc **dsite, unsigned int *nsites)
{
	long *data;
	unsigned int i, j;
	Dnd_site_desc *drop_site;

	data = prop;
	(void)*data++;	/* Version Number */

	*nsites = (int)*data++;

	drop_site = (Dnd_site_desc *) xv_calloc(*nsites,
								(unsigned)sizeof(Dnd_site_desc));

	for (i = 0; i < *nsites; i++) {
		drop_site[i].window = (Window) * data++;
		drop_site[i].site_id = (long)*data++;
		drop_site[i].flags = (unsigned long)*data++;	/* flags */
		if (*data++ == DND_RECT_SITE) {
			drop_site[i].nrects = (int)*data++;
			drop_site[i].rect = (DndRect *) xv_calloc(drop_site[i].nrects,
					(unsigned)sizeof(DndRect));
			for (j = 0; j < drop_site[i].nrects; j++) {
				drop_site[i].rect[j].x = (int)*data++;
				drop_site[i].rect[j].y = (int)*data++;
				drop_site[i].rect[j].w = (unsigned int)*data++;
				drop_site[i].rect[j].h = (unsigned int)*data++;
			}
		}
		else {	/* DND_WINDOW_SITE */
			drop_site[i].nrects = (int)*data++;
			drop_site[i].rect = (DndRect *) xv_calloc(drop_site[i].nrects,
					(unsigned)sizeof(DndRect));
			for (j = 0; j < drop_site[i].nrects; j++) {
				Window root, xid;
				int x, y;
				unsigned int w, h;
				unsigned int bw, depth;

				xid = (Window)*data++;
				if (!XGetGeometry(dpy, xid, &root, &x, &y, &w,
										&h, &bw, &depth)) {
					/* XXX: Handle Bad Window */
					/* XXX: Skip it for now */
					drop_site[i].rect[j].x = 0;
					drop_site[i].rect[j].y = 0;
					drop_site[i].rect[j].w = 100;
					drop_site[i].rect[j].h = 100;
				}
				else {
					int dstX, dstY;
					Window child;

					/* Window coords must be in coord space of top level
					 * window.
					 */
					SERVERTRACE((960, "XTranslateCoordinates: 0x%lx 0x%lx\n", *data, dest_window));
					if (!XTranslateCoordinates(dpy, xid,
									dest_window, 0, 0, &dstX, &dstY, &child)) {
						/* Different Screens */
						break;
					}
					else {
						drop_site[i].rect[j].x = dstX;
						drop_site[i].rect[j].y = dstY;
						drop_site[i].rect[j].w = w + 2 * bw;	/*Includes border */
						drop_site[i].rect[j].h = h + 2 * bw;
					}
				}
			}
		}
	}
	*dsite = drop_site;
	return (DND_SUCCEEDED);
}

static int SendDndEvent(Dnd_info *dnd, DndMsgType type, int subtype,
							XButtonEvent *ev)
{
	/* XKeyEvent, XButtonEvent and XMotionEvent have the same fields
	 * up to state
	 */
	XEvent cM;
	Event event;
	const char *debugname = 0;

	cM.xclient.type = ClientMessage;
	cM.xclient.display = ev->display;
	cM.xclient.format = 32;
	event_init(&event);

	switch (type) {
		case Dnd_Trigger_Remote:
			{
				long flags = DND_ACK_FLAG;

				if (dnd->type == DND_MOVE)
					flags |= DND_MOVE_FLAG;
				if (dnd->transientSel)
					flags |= DND_TRANSIENT_FLAG;
				if (dnd->dropSite.flags & DND_FORWARDED_FLAG)
					flags |= DND_FORWARDED_FLAG;

				debugname = "_SUN_DRAGDROP_TRIGGER";
				cM.xclient.message_type = dnd->atom[TRIGGER];
				cM.xclient.window = dnd->dropSite.window;
				cM.xclient.data.l[0] = (Atom) xv_get(DND_PUBLIC(dnd), SEL_RANK);
				cM.xclient.data.l[1] = ev->time;
				cM.xclient.data.l[2] = (ev->x_root << 16) | ev->y_root;
				cM.xclient.data.l[3] = dnd->dropSite.site_id;	/* Site ID */
				cM.xclient.data.l[4] = flags;
			}
			break;
		case Dnd_Trigger_Local:
			{
				int x, y;
				Window child;
				Xv_Window dropObject = win_data(ev->display,
						dnd->dropSite.window);
				long flags = DND_ACK_FLAG;

				/* Indicate that this is a local event */
				long local_flags = DND_LOCAL;

				if (dnd->type == DND_MOVE)
					flags |= DND_MOVE_FLAG;
				if (dnd->transientSel)
					flags |= DND_TRANSIENT_FLAG;
				if (dnd->dropSite.flags & DND_FORWARDED_FLAG) {
					flags |= DND_FORWARDED_FLAG;
					local_flags |= DND_FORWARDED;
				}

				debugname = "_SUN_DRAGDROP_TRIGGER";
				cM.xclient.message_type = dnd->atom[TRIGGER];
				cM.xclient.window = dnd->dropSite.window;
				cM.xclient.data.l[0] = (Atom) xv_get(DND_PUBLIC(dnd), SEL_RANK);
				cM.xclient.data.l[1] = ev->time;
				cM.xclient.data.l[2] = (ev->x_root << 16) | ev->y_root;
				cM.xclient.data.l[3] = dnd->dropSite.site_id;	/* Site ID */
				cM.xclient.data.l[4] = flags;

				event_init(&event);
				event_set_window(&event, dropObject);
				event_set_action(&event,
						(dnd->type == DND_MOVE ? ACTION_DRAG_MOVE :
								ACTION_DRAG_COPY));

				SERVERTRACE((960, "XTranslateCoordinates: 0x%lx 0x%lx\n", ev->window, dnd->dropSite.window));
				if (!XTranslateCoordinates(ev->display, ev->window,
								dnd->dropSite.window, ev->x,
								ev->y, &x, &y, &child)) {
					/* Different Screens */
					return (DND_ERROR);
				}

				/* Set the time of the trigger event */
				event.ie_time.tv_sec = ((unsigned long)ev->time) / 1000;
				event.ie_time.tv_usec =
						(((unsigned long)ev->time) % 1000) * 1000;

				event_set_x(&event, x);
				event_set_y(&event, y);
				/* Indicate that this is a local event */
				event_set_flags(&event, local_flags);
				event_set_xevent(&event, &cM);

				if (win_post_event(dropObject, &event,
								NOTIFY_IMMEDIATE) !=
						NOTIFY_OK) return (DND_ERROR);

				return DND_SUCCEEDED;
			}
			/*NOTREACHED*/
			break;
		case Dnd_Preview:
			{
				Xv_Window eventObject = win_data(ev->display,
						(Window)dnd->siteRects[dnd->eventSiteIndex].window);
				/* The original XView Dnd protocol had no information about
				 * the drag source in the preview client messages.
				 * Therefore, there was no way to establish a communication
				 * between the drag source and the preview receiver, 
				 * the main purpose of such a communication would be a
				 * 'rejection'. The field data.l[4] was taken by the
				 * DND_FORWARDED info, which takes only 1 bit.
				 *
				 * Now, I want to include the 'forwarded' situation into
				 * data.l[2] which contains the mouse position in the
				 * following way:
				 * 1111111111111111 1 111111111111111
				 * x_root (16 bits) ^ y_root (15 bits)
				 *                  |
				 *                  Forwarded
				 *
				 * When this has been thoroughly tested, the data.l[4] field
				 * can be used for the window ID of the drag source - 
				 * and we can (in analogy to Xdnd) provide a property with
				 * that TARGETS or similar....
				 * Reference (erfihlwebfrygjbv)
				 *
				 * However, if I send such a preview event to a client that
				 * is running against the 'standard' XView library, it will
				 * not understand.
				 * Our new XView4.0 clients set the bit
				 * DND_EXPECT_NEW_PREVIEW_EVENT in their drop sites - so we
				 * can recognize them.
				 */

				debugname = "_SUN_DRAGDROP_PREVIEW";
				cM.xclient.message_type = dnd->atom[PREVIEW];
				cM.xclient.window = dnd->siteRects[dnd->eventSiteIndex].window;
				cM.xclient.data.l[0] = subtype;
				cM.xclient.data.l[1] = ev->time;
				cM.xclient.data.l[3] = dnd->siteRects[dnd->eventSiteIndex].site_id;

				if (dnd->siteRects[dnd->eventSiteIndex].flags
											& DND_EXPECT_NEW_PREVIEW_EVENT)
				{
					unsigned event_forwarded = 0;
					/* there is a new application that knows about
					 * the new preview event
					 */
					if (dnd->siteRects[dnd->eventSiteIndex].flags
											& DND_FORWARDED_FLAG)
					{
						event_forwarded = 0x8000;
					}

					cM.xclient.data.l[2] = (ev->x_root << 16)
											| event_forwarded
											| ev->y_root;
					/* Reference (erfihlwebfrygjbv) */
					cM.xclient.data.l[4] = xv_get(dnd->parent, XV_XID);
				}
				else {
					/* there is an old application that expects the old
					 * preview events.
					 */
					cM.xclient.data.l[2] = (ev->x_root << 16) | ev->y_root;
					if (dnd->siteRects[dnd->eventSiteIndex].flags
												& DND_FORWARDED_FLAG)
						cM.xclient.data.l[4] = DND_FORWARDED_FLAG;
					else
						cM.xclient.data.l[4] = 0;
				}

				if (eventObject) {
					return local_preview(eventObject, subtype,
								(XMotionEvent *)ev,
								dnd->siteRects + dnd->eventSiteIndex, &cM);
				}
			}
			break;
		default:
			return (DND_ERROR);
	}
	/* SUPPRESS 68 */
	return DndSendEvent(ev->display, &cM, debugname);
}

static int FindDropSite(Dnd_info *dnd, Dnd_site_desc *dsl, /* drop site list */
						unsigned int nsites, Dnd_site_desc *site)
{
	int i, j;

	for (i = 0; i < nsites; i++) {
		for (j = 0; j < dsl[i].nrects; j++) {
			if (DND_POINT_IN_RECT(&dsl[i].rect[j], dnd->drop_target_x,
							dnd->drop_target_y)) {
				site->window = dsl[i].window;
				site->site_id = dsl[i].site_id;
				site->flags = dsl[i].flags;
				return (True);
			}
		}
	}
	return (False);
}

/* DND_HACK begin */
static Window FindLeafWindow(XButtonEvent *ev)
{
	Display *dpy = ev->display;
	Window srcXid = ev->window, dstXid = ev->root;
	int srcX = ev->x, srcY = ev->y, dstX, dstY;
	Window child;

	do {
		SERVERTRACE((960, "XTranslateCoordinates: 0x%lx 0x%lx\n", srcXid, dstXid));
		if (!XTranslateCoordinates(dpy, srcXid, dstXid, srcX, srcY, &dstX,
						&dstY, &child))
			return (DND_ERROR);	/* Different Screens !! */

		if (!child)
			break;

		srcXid = dstXid;
		dstXid = child;
		srcX = dstX;
		srcY = dstY;
	} while (child);

	return (dstXid);
}

static int IsV2App(Display *dpy, Window window, Dnd_info *dnd, XButtonEvent *ev)
{
	Atom type;
	int format;
	unsigned long nitems, remain;
	unsigned char *data;
	Atom v2_app = xv_get(XV_SERVER_FROM_WINDOW(dnd->parent),
									SERVER_ATOM, "_XVIEW_V2_APP");

	if (!window)
		return DND_ILLEGAL_TARGET;

	if (XGetWindowProperty(dpy, window, v2_app, 0L, 1L, False, AnyPropertyType,
						&type, &format, &nitems, &remain, &data) != Success)
	{
		return DND_ERROR;
	}
	else if (type == None) {
		return DND_ILLEGAL_TARGET;
	}
	else {
		dnd->dropSite.site_id = 0;
		dnd->dropSite.window = FindLeafWindow(ev);
		dnd->is_old = True;
		XFree((char *)data);
		return DND_SUCCEEDED;
	}
}
/* DND_HACK end */


static int send_preview_event(Dnd_info *dnd, int siteindex, XEvent *e)
{
	Display *dpy;
	Window child, srcXid, dstXid;
	int srcX, srcY, dstX, dstY, window_count;
	long *interest_prop;
	int oldsiteindex = dnd->eventSiteIndex;
	int reject = FALSE;
	int check_for_properties = 0;

	SERVERTRACE((TLXDND+20, "%s: evsi=%d siteindex=%d\n", __FUNCTION__,
								oldsiteindex, siteindex));
	if (e->type != MotionNotify && e->type != KeyRelease)  /* ACTION_STOP */
	{
		fprintf(stderr, "%s-%d: unexpected event type %d in send_preview_event\n",
				__FILE__, __LINE__, e->type);
		return DND_ERROR;
	}

	SERVERTRACE((TLXDND+15, "%s ------------------------\n", __FUNCTION__));
	/* No Site yet */
	if (oldsiteindex == DND_NO_SITE) {
		dnd->eventSiteIndex = siteindex;
		/* Moved into a new site */
		if (siteindex != DND_NO_SITE) {
			int curflags = dnd->siteRects[siteindex].flags;

			if (curflags & DND_ENTERLEAVE) {
				if (SendPreviewEvent(dnd, dnd->siteRects + siteindex,
								EnterNotify, &e->xmotion) != DND_SUCCEEDED)
					return DND_ERROR;
			}
			if ((curflags & ALL_DATAFLAGS) != 0)
				reject = ((curflags & dnd->current_senderflags) == 0);
			SERVERTRACE((200, "senderflags %x    dsflags %x, reject=%d\n",
				dnd->current_senderflags, curflags & ALL_DATAFLAGS, reject));
			UpdateGrabCursor(dnd, EnterNotify, reject, e->xmotion.time);
			return DND_SUCCEEDED;
		}
	}
	else if (oldsiteindex != siteindex) {
		/* Tell the old site goodbye */
		if (dnd->siteRects[oldsiteindex].flags & DND_ENTERLEAVE) {
			if (SendPreviewEvent(dnd, dnd->siteRects + oldsiteindex,
								LeaveNotify, &e->xmotion) != DND_SUCCEEDED)
				return DND_ERROR;
		}
		UpdateGrabCursor(dnd, LeaveNotify, FALSE, e->xmotion.time);
		dnd->eventSiteIndex = siteindex;
		/* Say hi to the new site */
		if (siteindex != DND_NO_SITE) {
			int curflags = dnd->siteRects[siteindex].flags;

			if (curflags & DND_ENTERLEAVE) {
				if (SendPreviewEvent(dnd, dnd->siteRects + siteindex,
								EnterNotify, &e->xmotion) != DND_SUCCEEDED)
					return DND_ERROR;
			}
			if ((curflags & ALL_DATAFLAGS) != 0)
				reject = ((curflags & dnd->current_senderflags) == 0);
			SERVERTRACE((200, "senderflags %x    dsflags %x, reject=%d\n",
				dnd->current_senderflags, curflags & ALL_DATAFLAGS, reject));
			UpdateGrabCursor(dnd, EnterNotify, reject, e->xmotion.time);
		}
		/* Moving through the current event site */
		return DND_SUCCEEDED;
	}
	else if (oldsiteindex == siteindex) {
		SERVERTRACE((TLXDND+15, "%s: flags=%x, fl&mot %x\n", __FUNCTION__,
				dnd->siteRects[oldsiteindex].flags,
				dnd->siteRects[oldsiteindex].flags & DND_MOTION));
		if (dnd->siteRects[oldsiteindex].flags & DND_MOTION) {
			SERVERTRACE((TLXDND+15, "%s\n", __FUNCTION__));
			if (SendPreviewEvent(dnd, dnd->siteRects + oldsiteindex,
								MotionNotify, &e->xmotion) != DND_SUCCEEDED)
				return DND_ERROR;
		}
		return DND_SUCCEEDED;
	}

	/* if we come here, we have several possibilities: */
	/* ***FIRST: we have a 'full featured' olwm */
	if (dnd->rects_contain_xdnd) {
		/* then we are over the root window or some non-dnd-window */
		return DND_SUCCEEDED;
	}

	/* now we must do quite a lot of work ourselves.
	 * The dsdm functionality is really a good idea...
	 */

	if (dnd->siteRects) {
		/* ***SECOND: we have received an answer on _SUN_DRAGDROP_SITE_RECTS,
		 *            but this has probably been an olwm that knows nothing
		 *            about XdndAware
		 */
		check_for_properties = 1; /* only XdndAware */
	}
	else {
		/* ***OTHERWISE: we must be aware that there are drop sites of any
		 *               kind: XdndAware or _SUN_DRAGDROP_INTEREST
		 */
		check_for_properties = 2; /* XdndAware, _SUN_DRAGDROP_INTEREST */
	}

	dpy = e->xany.display;
	srcXid = e->xmotion.root;
	dstXid = e->xmotion.root;
	srcX = e->xmotion.x_root;
	srcY = e->xmotion.y_root;
	window_count = 0;
	interest_prop = NULL;

	do {
		SERVERTRACE((960, "XTranslateCoordinates: 0x%lx 0x%lx\n", srcXid, dstXid));
		if (!XTranslateCoordinates(dpy, srcXid, dstXid, srcX, srcY, &dstX,
						&dstY, &child))
			return DND_ERROR;	/* Different Screens !! */

		srcXid = dstXid;
		dstXid = child;
		srcX = dstX;
		srcY = dstY;

		/* If this is the first time through the loop and child == NULL
		 * meaning there are no mapped childern of the root, assume it
		 * is a root window drop.  This of course won't work if someone
		 * is using a virtual window manager.
		 */
		if (!window_count && !child) {
			if (None != dnd->last_xdnd_toplevel) {
				send_xdnd_leave(dpy, dnd->last_xdnd_toplevel, dnd,
												e->xmotion.time);
				dnd->last_xdnd_toplevel = None;
			}
			return DND_ROOT;
		}

		window_count++;

		if (child) {
			Atom *atoms;
			int i, count;
			Atom type;
			int format;
			unsigned long nitems, remain;
			unsigned char *data;
			int is_toplevel = FALSE;
			int have_intrst = FALSE;
			int have_xdnd = FALSE;

			/* which properties do we have on that child? */
			if ((atoms = XListProperties(dpy, child, &count))) {
				for (i = 0; i < count; i++) {
					if (atoms[i] == dnd->atom[WMSTATE]) is_toplevel = TRUE;
					else if (atoms[i] == dnd->atom[INTEREST]) have_intrst =TRUE;
					else if (atoms[i] == dnd->atom[XdndAware]) have_xdnd =TRUE;
				}

				XFree(atoms);
				/* we saw no WM_STATE, let's dive deeper */
				if (! is_toplevel) continue;
			}
			else {
				/* no properties at all, let's dive deeper */
				continue;
			}

			/* which properties are we interested in ? */
			if (check_for_properties >= 2 && have_intrst) {
				if (XGetWindowProperty(dpy, child, dnd->atom[INTEREST], 0L,
							65535L, False, AnyPropertyType, &type, &format,
							&nitems, &remain, &data)
					!= Success) {
					return DND_ERROR;
				}
				if (type == None) return DND_ERROR;

				/* Remember the last interest property we
				 * see on our way out to the WM_STATE prop.
				 */
				if (interest_prop)
					XFree((char *)interest_prop);
				interest_prop = (long *)data;

				if (None != dnd->last_xdnd_toplevel) {
					send_xdnd_leave(dpy, dnd->last_xdnd_toplevel, dnd,
												e->xmotion.time);
					dnd->last_xdnd_toplevel = None;
				}
				/* now, having seen WM_STATE and _SUN_DRAGDROP_INTEREST,
				 * it's safe to jump out of this loop.
				 */
				break;
			}

			if (check_for_properties >= 1) {
				if (have_xdnd) {
					if (child == dnd->last_xdnd_toplevel) {
						send_xdnd_position(dnd, child, &e->xmotion);
					}
					else if (None != dnd->last_xdnd_toplevel) {
						send_xdnd_leave(dpy, dnd->last_xdnd_toplevel, dnd,
														e->xmotion.time);
						send_xdnd_enter(dnd, child, &e->xmotion,
										XDND_MY_VERSION);
						send_xdnd_position(dnd, child, &e->xmotion);
					}
					else {
						send_xdnd_enter(dnd, child, &e->xmotion,
										XDND_MY_VERSION);
						send_xdnd_position(dnd, child, &e->xmotion);
					}
					dnd->last_xdnd_toplevel = child;
				}
				else {
					if (None != dnd->last_xdnd_toplevel) {
						send_xdnd_leave(dpy, dnd->last_xdnd_toplevel, dnd,
													e->xmotion.time);
						dnd->last_xdnd_toplevel = None;
					}
				}
			}
			return DND_SUCCEEDED;
		}
	} while (child);

	/* The idea here is that if we only do one xtranslate before we hit the
	 * root window, then the user dropped on the root.
	 */
	if (interest_prop) {
		Dnd_site_desc *drop_site = NULL;
		unsigned int i, nsites;

		/* This might be a legal drop site. We will
		 * need to dig out the _SUN_DRAGDROP_INTEREST
		 * property, construct the rects and determine
		 * if the drop happened within a drop region.
		 */
		ConstructSiteList(dpy, child, interest_prop, &drop_site, &nsites);
		XFree((char *)interest_prop);
		if (!FindDropSite(dnd, drop_site, nsites, &dnd->dropSite)) {
			if (drop_site) {
				for (i = 0; i < nsites; i++) {
					if (drop_site[i].rect) XFree((char *)drop_site[i].rect);
				}
				XFree((char *)drop_site);
			}
			return IsV2App(dpy, child, dnd, (XButtonEvent *)e);
		}
		else {
			for (i = 0; i < nsites; i++) {
				if (drop_site[i].rect) XFree((char *)drop_site[i].rect);
			}
			XFree((char *)drop_site);
			return DND_SUCCEEDED;
		}
	}

	return DND_ILLEGAL_TARGET;
}

static int determine_site_index(Dnd_info *dnd, Display *dpy, Window rt,
							int xroot, int yroot)
{
	int i;

	/* Determine the number of the screen that the mouse is currently in. */
	if (dnd->lastRootWindow != rt) {	/* Same root window? */
		dnd->lastRootWindow = rt;	/* Cache root window */
		for (i = 0; i < ScreenCount(dpy); i++) {
			if (rt == RootWindowOfScreen(ScreenOfDisplay(dpy, i)))
				dnd->screenNumber = i;
		}
	}

	for (i = 0; i < dnd->numSites; i++) {
		if (SCREENS_MATCH(dnd,i)
			&& POINT_IN_SITE(dnd->siteRects[i], xroot, yroot))
		{
			return i;
		}
	}
	return DND_NO_SITE;
}

static int find_site(Dnd_info *dnd, XMotionEvent *e)
{
	int indx;

	if (! dnd->siteRects) {
		return send_preview_event(dnd, DND_NO_SITE, (XEvent *) e);
	}

	indx = determine_site_index(dnd, e->display, e->root, e->x_root, e->y_root);
	if (indx >= 0) {
		dnd->lastSiteIndex = indx;
		return send_preview_event(dnd, dnd->lastSiteIndex, (XEvent *) e);
	}
	return send_preview_event(dnd, DND_NO_SITE, (XEvent *) e);
}

/* DND_HACK begin */

/* The code highlighted by the words DND_HACK is here to support dropping
 * on V2 clients.  The V3 drop protocol is not compatibile with the V2.
 * If we detect a V2 application, by a property on the its frame, we try
 * to send an V2 style drop event.   This code can be removed once we decide
 * not to support running V2 apps with the latest release.
 */

static int SendOldDndEvent(Dnd_info *dnd, XButtonEvent *buttonEvent)
{
    Selection_requestor	 req;
    unsigned long	 length;
    int			 format;
    char		*data;
    int			 i = 0;
    long		 msg[5];

    req = xv_create(dnd->parent, SELECTION_REQUESTOR,
			      SEL_RANK, (Atom)xv_get(DND_PUBLIC(dnd), SEL_RANK),
			      SEL_OWN,	True,
			      SEL_TYPE_NAME,	"FILE_NAME",
			      NULL);

    do {
        data = (char *)xv_get(req, SEL_DATA, &length, &format);
        if (length != SEL_ERROR)
	    break;
        else {
	    i++;
	    if (i == 1)
	        xv_set(req, SEL_TYPE, XA_STRING, NULL);
	    else if (i == 2)
	        xv_set(req, SEL_TYPE_NAME, "TEXT", NULL);
	    else
		return(DND_ERROR);
	}
	/* SUPPRESS 558 */
    } while(True);

    msg[0] = XV_POINTER_WINDOW;
    msg[1] = buttonEvent->x;
    msg[2] = buttonEvent->y;
    msg[3] = (long)xv_get(dnd->parent, XV_XID);
    msg[4] = (long)xv_get(XV_SERVER_FROM_WINDOW(dnd->parent),
				SERVER_ATOM, "DRAG_DROP");

    XChangeProperty(XV_DISPLAY_FROM_WINDOW(dnd->parent), (Window)msg[3],
                    (Atom)msg[4], XA_STRING, 8, PropModeReplace,
                    (unsigned char *)data, (int)strlen(data)+1);

    if (i == 0)
        xv_send_message(dnd->parent, dnd->dropSite.window, "XV_DO_DRAG_LOAD",
			32, (Xv_opaque *)msg, (int)sizeof(msg));
    else if (dnd->type == DND_COPY)
        xv_send_message(dnd->parent, dnd->dropSite.window, "XV_DO_DRAG_COPY",
			32, (Xv_opaque *)msg, (int)sizeof(msg));
    else
        xv_send_message(dnd->parent, dnd->dropSite.window, "XV_DO_DRAG_MOVE",
			32, (Xv_opaque *)msg, (int)sizeof(msg));
    return(DND_SUCCEEDED);
}
/* DND_HACK end */

typedef Bool (*DndEventWaiterFunc)(Display *, XEvent *, XPointer);

static int wait_for_dnd_event(Display *dpy, Window window, int eventType,
 					Atom target, struct timeval *timeout, XEvent *event,
					DndEventWaiterFunc MatchFunc)
{
	fd_set xFd;
	int nFd;
	DnDWaitEvent wE;
	struct timeval myTimeout, *sto;

	if (timeout) {
		myTimeout = *timeout;
		sto = &myTimeout;
	}
	else {
		sto = NULL;
	}
	wE.window = window;
	wE.eventType = eventType;
	wE.target = target;

	/* Couldn't it be that the event we are waiting for
	 * is already in the event queue ?
	 */
	if (XCheckIfEvent(dpy, event, MatchFunc, (XPointer)&wE))
		return DND_SUCCEEDED;

	FD_ZERO(&xFd);

	do {
		FD_SET(XConnectionNumber(dpy), &xFd);
		if (!(nFd = select(XConnectionNumber(dpy) + 1, &xFd, NULL, NULL, sto)))
			return DND_TIMEOUT;
		else if (nFd == -1) {
			if (errno != EINTR)
				return DND_ERROR;
		}
		else {
			if (XCheckIfEvent(dpy, event, MatchFunc, (XPointer)&wE))
				return DND_SUCCEEDED;
		}
		/* SUPPRESS 558 */
	} while (True);

 /*NOTREACHED*/
}

/*ARGSUSED*/
static Bool match_dnd_event(Display *dpy, XEvent *event, XPointer cldt)
{
	DnDWaitEvent *wE = (DnDWaitEvent *) cldt;
	Atom target = 0;

	if (event->type == SelectionRequest)
		target = event->xselectionrequest.target;

	if ((event->type == wE->eventType) &&
			(event->xany.window == wE->window) && (target == wE->target))
		return (True);
	else
		return (False);
}

static int WaitForAck(Dnd_info *dnd, Xv_Drawable_info *info)
{
	Display *dpy = xv_display(info);
	XEvent event;
	Atom property;
	int status = DND_SUCCEEDED;

	/* Wait for the dest to respond with an _SUN_DRAGDROP_ACK.
	 * XXX: Should check timestamp.  Sec 2.2 ICCCM
	 */
	if ((status = wait_for_dnd_event(dpy, xv_xid(info), SelectionRequest,
						dnd->atom[ACK], &dnd->timeout, &event, match_dnd_event))
			!= DND_SUCCEEDED)
		goto BailOut;

	/* If the property field is None, the requestor is an obsolete
	 * client.   Sec. 2.2 ICCCM
	 */
	if (event.xselectionrequest.property == None)
		property = event.xselectionrequest.target;
	else
		property = event.xselectionrequest.property;

	/* we are also prepared for the new (2026-11-17) _DRA_SELECTION_NOTIFY
	 * mechanism
	 */
	if (property == dnd->atom[NOTIFY]) {
		XEvent cM;

		cM.xclient.type = ClientMessage;
		cM.xclient.format = 32;
		cM.xclient.message_type = property;
		cM.xclient.window = event.xselectionrequest.requestor;
		cM.xclient.data.l[0] = event.xselectionrequest.selection;
		cM.xclient.data.l[1] = event.xselectionrequest.target;
		cM.xclient.data.l[2] = event.xselectionrequest.target;
		cM.xclient.data.l[3] = 0L;
		cM.xclient.data.l[4] = 0L;
		if (DndSendEvent(dpy, &cM, "SelNtfy2") != DND_SUCCEEDED) {
			status = DND_ERROR;
		}
	}
	else {
		XEvent selNotEv;

		/* If the destination ACK'ed us, send it back a NULL reply. */
		/* Should be prepared to handle bad alloc errors from the
		 * server.  On the other hand, if the server has a memory problem
		 * with such a timy request, we might as well go home...
		 */
		XChangeProperty(dpy, event.xselectionrequest.requestor,
				property, event.xselectionrequest.target, 32,
				PropModeReplace, (unsigned char *)NULL, 0);

		selNotEv.xselection.type = SelectionNotify;
		selNotEv.xselection.display = dpy;
		selNotEv.xselection.requestor = event.xselectionrequest.requestor;
		selNotEv.xselection.selection = event.xselectionrequest.selection;
		selNotEv.xselection.target = event.xselectionrequest.target;
		selNotEv.xselection.property = property;
		selNotEv.xselection.time = event.xselectionrequest.time;

		/* SUPPRESS 68 */
		if (DndSendEvent(dpy, &selNotEv, "SelNtfy") != DND_SUCCEEDED) {
			status = DND_ERROR;
		}
	}

  BailOut:
	return status;
}

static int SendTrigger(Dnd_info *dnd, Xv_Drawable_info *info,
						XButtonEvent *buttonEvent, int local)
{
	if (local) {
		int value;
		Xv_Server server = XV_SERVER_FROM_WINDOW(dnd->parent);
		Attr_attribute dndKey = xv_get(server, SERVER_DND_ACK_KEY);

		xv_set(server, XV_KEY_DATA, dndKey, (long)False, NULL);

		if ((value=SendDndEvent(dnd,Dnd_Trigger_Local,0,buttonEvent))
				== DND_SUCCEEDED) {
			if ((int)xv_get(server, XV_KEY_DATA, dndKey))
				value = DND_SUCCEEDED;
			else
				value = DND_TIMEOUT;
		}
		return (value);
	}
	else {
		if (SendDndEvent(dnd, Dnd_Trigger_Remote, 0, buttonEvent)
				== DND_SUCCEEDED) {
			int value;

			/* DND_HACK begin */
			if ((value = WaitForAck(dnd, info)) == DND_TIMEOUT) {
				if (dnd->is_old) return SendOldDndEvent(dnd, buttonEvent);
			}
			return value;
			/* DND_HACK end */
		}
		else
			return (DND_ERROR);
	}
}

#ifdef NO_XDND
#else /* NO_XDND */

static void delegate_convert_done(Selection_owner xdnd, Xv_opaque buf,
									Atom target)
{
	Drag_drop dnd_public = xv_get(xdnd, XV_KEY_DATA, dnd_key);
	Dnd_info *dnd = DND_PRIVATE(dnd_public);

	/* we come here when we have processed a selection request
	 * In the xterm case, we should give up our selection(s)
	 */
	if (dnd->was_xterm) {
		if (dnd->transientSel) {
			xv_set(dnd_public, SEL_OWN, False, NULL);
		}
		dnd->was_xterm = FALSE;
	}
}

typedef int (*convert_func)(Selection_owner,Atom *,Xv_opaque *, unsigned long *,int *);

/* this is the selection owner that handles Xdnd drop requests */
static int delegate_convert_selection(Selection_owner selown, Atom *type,
				Xv_opaque *value, unsigned long *length, int *format)
{
	Drag_drop dnd_public = xv_get(selown, XV_KEY_DATA, dnd_key);
	convert_func cf = (convert_func)xv_get(dnd_public, SEL_CONVERT_PROC);
	Dnd_info *dnd = DND_PRIVATE(dnd_public);
	Xv_opaque server = XV_SERVER_FROM_WINDOW(dnd->parent);

	SERVERTRACE((TLXDND, "received sel req '%s'\n", 
						(char *)xv_get(server, SERVER_ATOM_NAME, *type)));

	if (*type == xv_get(server, SERVER_ATOM, "XdndFinished")) {
		/* in win_input.c, we 'convert' a XdndFinished client message
		 * into a Selection request. It will (hopefully) do no harm
		 * if we refuse..  the only purpose of the whole thing was
		 * to disown the XdndSelection
		 */
		xv_set(selown, SEL_OWN, FALSE, NULL);
		xv_set(dnd_public, SEL_OWN, FALSE, NULL);
		return FALSE;
	}

	/* we do not want to be too clever here on this generic level
	 * where we know nothing....
	 */ 
	return (*cf)(dnd_public, type, value, length, format);
}

#endif /* NO_XDND */

#define	DND_XTERM 66
#define	DND_XDND 67

static int is_xterm(Dnd_info *dnd, Window topwin, XButtonEvent *ev)
{
	Window dropwin;

	/* now, we want to be able to drop on xterms:
	 * all you need to do is giving xterm a translation of the form
	 *
	 * XTerm*vt100.translations: #override\n\
	 *     ...
	 *     ...
	 *    <ClientMessage>XdndDrop : insert-selection(XdndSelection)
	 *
	 *  ???????????????????????????
	 *
	 * Actually, this was a nice idea, however, the insert-selection
	 * action of xterm assumes (and checks...) that the triggering
	 * event is a button event...
	 *
	 * So, the next idea was to send it a Btn2Up event - but then
	 * we would have to become PRIMARY owner....
	 *
	 * Now, we send it a Btn5Up event: to make this work on the
	 * xterm side, we have to add a translation
	 *  ....
	 *    <Btn5Up>: insert-selection(XdndSelection)
	 *
	 * and set
	 *
	 *    XTerm*vt100.allowSendEvents: True
	 *
	 *
	 * I know, I know, Button 5 is used by mouse wheels......
	 * BUT - we can use a lot of modifiers, for example
	 * shift ctrl button1 button2 button3
	 * Then, the required Translation reads
	 *
	 *  Button1 Button2 Button3 Shift Ctrl<Btn5Up>: insert-selection(XdndSelection)
	 */
	Display *dpy = ev->display;
	XClassHint classhint;
	int i, have_xa_string = FALSE;

	/* just one moment: is it reasonable to play that pseudo-drop
	 * game with xterm? Even if the user has configured it like this:
	 * Btn1 Btn2 Btn3 s c<Btn5Up>: insert-selection(XdndSelection)
	 * we know (as of 20.10.2026) what xterm will request:
	 * UTF8_STRING
	 * TEXT
	 * COMPOUND_TEXT
	 * STRING
	 * Is there a way we can find out whether such a request can be
	 * honored? Because otherwise it makes no sense to send that 
	 * event - we should rather reply DND_ILLEGAL_TARGET...
	 *
	 * Convention: we expect XA_STRING in the basic_data_atoms
	 */

	for (i = 0; i < dnd->num_bda; i++) {
		if (dnd->basic_data_atoms[i] == XA_STRING) {
			have_xa_string = TRUE;
			break;
		}
	}

	if (! have_xa_string) {
		return DND_ILLEGAL_TARGET;
	}

	if (XGetClassHint(dpy, topwin, &classhint)) {
		if (0 == strcmp(classhint.res_class, "XTerm")) {
			/* now, in a classical xterm, the VT100 widget is the
			 * (only) child of the toplevel window
			 */
			Window rt, par, *ch = 0;
			unsigned int numch;

			if (XQueryTree(dpy, topwin, &rt, &par, &ch, &numch)) {
				if (numch == 1) {
					XEvent xb;

					dropwin = ch[0];

					xb.xbutton.type = ButtonRelease;

					xb.xbutton.window = dropwin;
					xb.xbutton.root = ev->root;
					xb.xbutton.subwindow = ev->subwindow;
					xb.xbutton.time = ev->time + 1;
					xb.xbutton.x = ev->x;
					xb.xbutton.y = ev->y;
					xb.xbutton.x_root = ev->x_root;
					xb.xbutton.y_root = ev->y_root;
					xb.xbutton.state = (ShiftMask | ControlMask |
								Button1Mask | Button2Mask | Button3Mask);
					xb.xbutton.button = 5;
					xb.xbutton.same_screen = TRUE;

					SERVERTRACE((TLXDND, "sending ButtonRelease to XTerm\n"));
					DndSendEvent(dpy, &xb, "ButtonRelease");
					return DND_XTERM;
				}
				if (ch) XFree(ch);
			}
		}
		XFree(classhint.res_class);
		XFree(classhint.res_name);
	}
	return DND_ERROR;
}

/*
 * See if the window has set the  _SUN_DRAGDROP_INTEREST atom.  If so, see if
 * the point at which the drop occured happed within a registered drop site.
 */
static int Verification(XButtonEvent *ev, Dnd_info *dnd)
{
	Window child;
	Display *dpy = ev->display;
	Window srcXid = ev->root, dstXid = ev->root;
	int srcX = ev->x_root,
			srcY = ev->y_root,

			dstX, dstY, root_window = False, window_count = 0;
	long *interest_prop = NULL;

	/* DND_HACK begin */
	dnd->is_old = False;
	/* DND_HACK end */

	do {
		SERVERTRACE((960, "XTranslateCoordinates: 0x%lx 0x%lx\n", srcXid, dstXid));
		if (!XTranslateCoordinates(dpy, srcXid, dstXid, srcX, srcY, &dstX,
						&dstY, &child))
			return DND_ERROR;	/* Different Screens !! */

		srcXid = dstXid;
		dstXid = child;
		srcX = dstX;
		srcY = dstY;

		/* If this is the first time through the loop and child == NULL
		 * meaning there are no mapped childern of the root, assume it
		 * is a root window drop.  This of course won't work if someone
		 * is using a virtual window manager.
		 */
		if (!window_count && !child)
			root_window = True;

		window_count++;

		if (child) {
			Atom *atoms;
			int i, count;
			Atom type;
			int format;
			unsigned long nitems, remain;
			unsigned char *data;
			int is_toplevel = FALSE;
			int have_intrst = FALSE;
			int have_xdnd = FALSE;

			/* which properties do we have on that child? */
			if ((atoms = XListProperties(dpy, child, &count))) {
				for (i = 0; i < count; i++) {
					if (atoms[i] == dnd->atom[WMSTATE]) is_toplevel = TRUE;
					else if (atoms[i] == dnd->atom[INTEREST]) have_intrst =TRUE;
					else if (atoms[i] == dnd->atom[XdndAware]) have_xdnd =TRUE;
				}

				XFree(atoms);
				if (! is_toplevel) {
					/* we saw no WM_STATE, let's dive deeper */
					continue;
				}
			}
			else {
				/* no properties at all, let's dive deeper */
				continue;
			}

			if (have_intrst) {
				/* Look for the interest property set on
				 * the icon, wm frame, or an application's
				 * top level window.
				 */
				if (XGetWindowProperty(dpy, child, dnd->atom[INTEREST], 0L, 65535L,
								False, AnyPropertyType, &type, &format,
								&nitems, &remain, &data)
						!= Success) {
					return (DND_ERROR);
				}
				else if (type != None) {
					Window ignore;

					/* Remember the last interest property we
					 * see on our way out to the WM_STATE prop.
					 */
					if (interest_prop)
						XFree((char *)interest_prop);
					interest_prop = (long *)data;

					SERVERTRACE((960, "XTranslateCoordinates: 0x%lx 0x%lx\n", srcXid, dstXid));
					(void)XTranslateCoordinates(dpy, srcXid, dstXid, srcX, srcY,
							&dstX, &dstY, &ignore);
					/* Save x,y coords of top level window
					 * of drop site.  Will use later.
					 */
					dnd->drop_target_x = dstX;
					dnd->drop_target_y = dstY;
				}
				break;
			}
			else if (have_xdnd) {
				/* we don't care about the version - they are all 5 anyway */
				send_xdnd_drop(dnd, child, ev);
				return DND_XDND;
			}
			else {
				/* If we saw the WM_STATE but didn't see an
				 * interest property, then this could be a
				 * V2 application.
				 */
				if (is_xterm(dnd, child, ev) == DND_XTERM) return DND_XTERM;
				return (IsV2App(dpy, child, dnd, ev));
			}
		}
	} while (child);

	/* The idea here is that if we only do one xtranslate before we hit the
	 * root window, then the user dropped on the root.
	 */
	if (root_window) {
		return DND_ROOT;
	}
	else if (interest_prop) {
		Dnd_site_desc *drop_site = NULL;
		unsigned int i, nsites;

		/* This might be a legal drop site. We will
		 * need to dig out the _SUN_DRAGDROP_INTEREST
		 * property, construct the rects and determine
		 * if the drop happened within a drop region.
		 */
		ConstructSiteList(dpy, child, interest_prop, &drop_site, &nsites);
		XFree((char *)interest_prop);
		if (!FindDropSite(dnd, drop_site, nsites, &dnd->dropSite)) {
			if (drop_site) {
				for (i = 0; i < nsites; i++) {
					if (drop_site[i].rect) XFree((char *)drop_site[i].rect);
				}
				XFree((char *)drop_site);
			}
			return IsV2App(dpy, child, dnd, ev);
		}
		else {
			for (i = 0; i < nsites; i++) {
				if (drop_site[i].rect) XFree((char *)drop_site[i].rect);
			}
			XFree((char *)drop_site);
			return DND_SUCCEEDED;
		}
	}

	return DND_ILLEGAL_TARGET;
}

/* I'm just 'saving atoms' .... */
static Atom InternSelection(Xv_server server, int n, XID xid)
{
    char buf[60]; 

	/* orig was
	 * sprintf(buf, "_SUN_DRAGDROP_TRANSIENT_%d_%ld", n, xid);
	 */
    sprintf(buf, "_SUN_DRAGDROP_TRANSIENT_%d", n);
    return xv_get(server, SERVER_ATOM, buf);
}

static int get_selection(Dnd_info *dnd, Display *dpy, struct timeval *lasttim)
{
	int i = 0;
	Atom seln;
	Xv_Server server = XV_SERVER_FROM_WINDOW(dnd->parent);
	XID xid;

	/* Application defined selection. */
	if (xv_get(DND_PUBLIC(dnd), SEL_OWN))
		return DND_SUCCEEDED;

	/* Create our own transient selection. */
	/* Look for a selection no one else is using. */

 	xid = (XID) xv_get(dnd->parent, XV_XID);

	/* This will become very slow if the app
	 * has > 100 selections in use.  We will go
	 * through > 100 XGetSelectionOwner() requests
	 * looking for a free selection.
	 *
	 * Dear people: I never even saw _SUN_DRAGDROP_TRANSIENT_2, let alone
	 * more than 100....
	 */
	for (i = 0;; i++) {
		seln = InternSelection(server, i, xid);
		if (XGetSelectionOwner(dpy, seln) == None) {
			dnd->transientSel = True;
			xv_set(DND_PUBLIC(dnd),
						SEL_RANK, seln,
						SEL_TIME, lasttim,
						SEL_OWN, TRUE,
						NULL);
			break;
		}
	}
	return DND_SUCCEEDED;
}

/* the purpose of this function is to eat all the MotionNotify events
 * in the input queue - EXCEPT for the last one
 */
static void want_last_motion(XEvent *ev)
{
	XEvent last;
	int count = 0;

	last.type = 0; /* nothing found yet */
	for (;;) {
		XEvent cur;

		if (XCheckTypedEvent(ev->xany.display, MotionNotify, &cur)) {
			last = cur;  /* now something has been found */
			if (++count >= 30) {
				/* don't swallow too many - the application might want
				 * to do something with them
				 */
				*ev = last;
				SERVERTRACE((900, "%s: dropped %d motions\n", __FUNCTION__,
										count));
				return;
			}
		}
		else {
			/* no more MotionNotify in the event queue */
			if (last.type) {
				*ev = last;
				SERVERTRACE((900, "%s: dropped %d motions\n", __FUNCTION__,
										count));
			}
			return;
		}
	}
}

extern Xv_object xview_x_input_readevent(Display *display, Event *event,
								Xv_object req_window, int block, int type,
								unsigned int xevent_mask, XEvent *rep);

static int internal_send_drop(Drag_drop dnd_public)
{
	Dnd_info *dnd = DND_PRIVATE(dnd_public);
	int status = DND_SUCCEEDED,
			button_released = False, win_was_deaf = False,
			stop = False;	/* Stop key pressed */
	Display *dpy;
	XEvent *ev, xevent;
	XButtonEvent *xb;
	Event event;
	Xv_Drawable_info *info;
	Window_info *win_info;
	unsigned long lasttime;
	struct timeval lasttimval;
	int indx;
	Atom *tl;
	Xv_server srv;

	if (! dnd_key) {
		dnd_key = xv_unique_key();
		dnd_transient_key = xv_unique_key();
		dnd_is_xdnd_key = xv_unique_key();
	}

	dnd->last_xdnd_toplevel = None;
	dnd->was_xterm = FALSE;
	event_init(&event);
	DRAWABLE_INFO_MACRO(dnd->parent, info);
	dpy = xv_display(info);
	srv = XV_SERVER_FROM_WINDOW(dnd->parent);
	lasttime = server_get_timestamp(srv);
	server_set_timestamp(srv, &lasttimval, 0L);

	/* set for all properties 'avail = TRUE' */
    xv_sel_free_property(srv, dpy, 0L);

	/* Assure that we have a selection to use. */
	if (get_selection(dnd, dpy, &lasttimval) == DND_SELECTION)
		return (DND_SELECTION);

	/* in our first version, we entered (hardcoded) 'text/plain'
	 * and 'text/uri-list' - not knowing, what is correct.
	 * Thinking about a way to ask (especially unknown subclasses)
	 * about a sort of TARGETS list, we came to the idea of using
	 * the attribute SEL_NEXT_ITEM, which has some advantages:
	 * - in the SELECTION package, it is a GET ONLY attribute
	 * - it belongs to the correct package, so no problems with
	 *   xv_check_bad_attr
	 * - it is an SEL_ATTR(ATTR_OPAQUE,	60), so, we can use it
	 *   to supply an Atom array to be filled
	 *
	 * However, this is only useful for subclasses of DRAGDROP.
	 * But a way to attach TARGETS to a dnd would also be a 
	 * convention to use SEL_NEXT_ITEM as a XV_KEY_DATA key
	 * to attach an Atom array
	 *
	 * Decision (10.03.2020): we use XV_KEY_DATA, SEL_NEXT_ITEM
	 * for a list of atoms. HOWEVER: this is not really TARGETS
	 * which contains a lot of ATOMS that are somehow 'secondary' like
	 * TARGETS, _SUN_SELECTION_END, _SUN_DRAGDROP_DONE, DELETE.
	 * 
	 * Convention: this atom list should contain ONLY atoms that
	 * describe the 'main data type' of the dragged data.
	 *
	 * (26.08.2026) we have new Attributes DND_BASIC_DATA_NAMES and
	 * DND_BASIC_DATA_ATOMS that replace the old XV_KEY_DATA, SEL_NEXT_ITEM
	 * convention.
	 */

	memset(dnd->targetlist, '\0', sizeof(dnd->targetlist));

	tl = dnd->basic_data_atoms;
	dnd->current_senderflags = 0;

	if (tl) {
		int i;
		dnd->numtargets = MAXTARGETS;
		for (i = 0; i < MAXTARGETS; i++) {
			if (i < dnd->num_bda) {
				dnd->targetlist[i] = tl[i];
				if (tl[i] == dnd->atom[STRING])
					dnd->current_senderflags |= DND_ACCEPT_STRING;
				if (tl[i] == dnd->atom[FILE_NAME])
					dnd->current_senderflags |= DND_ACCEPT_FILE;
				if (tl[i] == dnd->atom[CALENDAR])
					dnd->current_senderflags |= DND_ACCEPT_CALENDAR;
				if (tl[i] == dnd->atom[PIXMAP])
					dnd->current_senderflags |= DND_ACCEPT_PIXMAP;
			}
			else {
				dnd->targetlist[i] = (Atom)0;
				dnd->numtargets = i;
				break;
			}
		}
	}
	else {
		dnd->numtargets = 0;
	}

	if (dnd->current_senderflags == 0) {
		/* we offer "nothing specific" - let's act as if we offered
		 * EVERYTHING
		 */
		dnd->current_senderflags = ALL_DATAFLAGS;
	}

	if (dnd->numtargets > 0) {    /* Reference (khvertgkhbwerfv)  */
		/* this property is supposed to be used only during the
		 * preview phase
		 */
		XChangeProperty(dpy, xv_xid(info), dnd->atom[PREVIEW], XA_ATOM, 32,
						PropModeReplace, (unsigned char *)dnd->targetlist,
						dnd->numtargets);
	}

#ifdef NO_XDND
#else /* NO_XDND */

	/* our research about KDE tools (konqueror, kwrite, amarok)
	 * have shown that when you drag files from konqueror,
	 * if the applications ask the dragger to convert 'text/plain'
	 * konqueror will send a newline separated list of all
	 * dragged filenames.
	 * So, our idea here is to record a notion of a 'file drag'
	 * (probably from fileman or similar) and evaluate this
	 * later (in delegate_convert_selection) in case the 
	 * requestor asks for 'text/plain'
	 */
	if (! dnd->xdnd_owner) {
		dnd->xdnd_owner = xv_create(dnd->parent, SELECTION_OWNER,
				SEL_RANK, dnd->atom[XdndSelection],
				SEL_CONVERT_PROC, delegate_convert_selection,
				SEL_DONE_PROC, delegate_convert_done,
				XV_KEY_DATA, dnd_key, dnd_public,
				NULL);
	}
	xv_set(dnd->xdnd_owner,
			SEL_TIME,  &lasttimval,
			SEL_OWN, TRUE,
			NULL);
#endif /* NO_XDND */

	/* Need to grab the keyboard to get STOP key events. */

	if (XGrabKeyboard(dpy, xv_xid(info), FALSE, GrabModeAsync,
					GrabModeAsync, lasttime) != GrabSuccess) {
		status = DND_ERROR;
		goto BreakOut;
	}

	if (XGrabPointer(dpy, xv_xid(info), FALSE,
					(int)(ButtonMotionMask | ButtonReleaseMask),
					GrabModeAsync, GrabModeAsync, None, get_cursor(dnd),
					lasttime) != GrabSuccess) {
		status = DND_ERROR;

		XUngrabKeyboard(dpy, lasttime);
		goto BreakOut;
	}

	/* Contact DSDM. */
	contact_dsdm(dnd);

	ev = &xevent;

	/* If the app is deaf (BUSY), set this window as un-deaf so that
	 * xevent_to_event() will pass us the keyboard and mouse events.
	 */
	win_info = WIN_PRIVATE(dnd->parent);
	if (WIN_IS_DEAF(win_info)) {
		WIN_SET_DEAF(win_info, False);
		win_was_deaf = True;
	}
	do {
		xview_x_input_readevent(dpy, &event, dnd->parent, True, True,
				(int)(ButtonMotionMask|ButtonReleaseMask|KeyReleaseMask), ev);

		if (event_id(&event)==SHIFT_META || event_action(&event)==SHIFT_META) {
			if (action_select_is_down(&event)) {
				int i;
				DndSiteRects *site;

				fprintf(stderr, "\nroot pos (%d, %d)\n",
									ev->xkey.x_root, ev->xkey.y_root);
				for (i = 0; i < dnd->numSites; i++) {
					site = dnd->siteRects + i;
					if (SCREENS_MATCH(dnd, i) && POINT_IN_SITE(*site,
									ev->xkey.x_root, ev->xkey.y_root))
					{
						fprintf(stderr, "\t%d: id=%ld, w=%lx\n", i,
								site->site_id, site->window);
					}
				}
			}
		}
		switch (event_action(&event)) {
			case ACTION_SELECT:
			case ACTION_ADJUST:
			case ACTION_MENU:
				lasttime = ev->xbutton.time;
				server_set_timestamp(srv, NULL, lasttime);
				if (event_is_up(&event)) {
					unsigned int state = ev->xbutton.state;

					/* Remove the button that was just released from the
					 * state field, then check and see if any other buttons
					 * are pressed. If none are, then the drop happened.
					 */
					state &= ~(1 << (ev->xbutton.button + 7));
					if (!(state & (Button1Mask | Button2Mask | Button3Mask |
											Button4Mask | Button5Mask)))
					{
						button_released = True;
					}
				}
				break;
			case LOC_DRAG:
				want_last_motion(ev);
				lasttime = ev->xmotion.time;
				server_set_timestamp(srv, NULL, lasttime);
				SERVERTRACE((TLXDND+15, "%s: LOC_DRAG\n", __FUNCTION__));
				find_site(dnd, &ev->xmotion);
				break;
			case ACTION_STOP:
				lasttime = ev->xkey.time;
				server_set_timestamp(srv, NULL, lasttime);
				/* Send LeaveNotify if necessary */
				(void)send_preview_event(dnd, DND_NO_SITE, ev);
				stop = True;
				break;

			case WIN_CLIENT_MESSAGE:
				if (ev->xclient.message_type == dnd->atom[ACK]) {
					/* this is a 'Preview-Answer' !
					 * At the moment we consider data.l[0] as 'rejected',
					 * see also reference (jklvtrdgkhbegtr)
					 */
					UpdateGrabCursor(dnd, EnterNotify,
										(int)ev->xclient.data.l[0], lasttime);
				}
#ifdef NO_XDND
#else /* NO_XDND */
				else 
				/* derzeit fangen wir damit nicht viel an */
				if (ev->xclient.message_type == dnd->atom[XdndStatus]) {
					int accepted = (ev->xclient.data.l[1] & 1);

					SERVERTRACE((TLXDND, "\nXdndStatus:\n"));
					SERVERTRACE((TLXDND, "data[0] = %lx       window\n",
								ev->xclient.data.l[0]));
					SERVERTRACE((TLXDND+10, "data[1] = %lx       %saccepted, want %smore\n",
								ev->xclient.data.l[1],
								(ev->xclient.data.l[1] & 1) ? "" : "not ",
								(ev->xclient.data.l[1] & 2) ? "" : "no "));
					SERVERTRACE((TLXDND+10, "data[2,3] = rect[%ld,%ld,%ld,%ld]\n",
								(ev->xclient.data.l[2] >> 16) & 0xffff,
								ev->xclient.data.l[2] & 0xffff,
								(ev->xclient.data.l[3] >> 16) & 0xffff,
								ev->xclient.data.l[3] & 0xffff));
					SERVERTRACE((TLXDND+10, "data[4] = %ld       action\n",
								ev->xclient.data.l[4]));

					if (dnd->xdnd_last_status_was_accept != accepted) {
						dnd->xdnd_last_status_was_accept = accepted;
						UpdateGrabCursor(dnd, EnterNotify,
									! accepted, lasttime);
					}
				}
				break;
#endif /* NO_XDND */
			case SEL_REQUEST:
				{
					XSelectionRequestEvent *req_event;

					SERVERTRACE((TLXDND, "SEL_REQUEST\n"));
					req_event = (XSelectionRequestEvent *)ev;

					xv_sel_handle_selection_request(req_event);
				}
				break;

			default:
				break;
		}
	} while (!button_released && !stop);

	if (win_was_deaf)
		WIN_SET_DEAF(win_info, True);

	server_set_timestamp(srv, NULL, lasttime);
	XUngrabPointer(dpy, lasttime);
	XUngrabKeyboard(dpy, lasttime);

	if (dnd->numtargets > 0) {
		/* this property is supposed to be used only during the
		 * preview phase - the preview phase is now over!
		 */
		XDeleteProperty(dpy, xv_xid(info), dnd->atom[PREVIEW]);
	}

	if (stop) {
		status = DND_ABORTED;
		goto BreakOut;
	}

	xb = &ev->xbutton;
	indx = determine_site_index(dnd, xb->display, xb->root, xb->x_root,
												xb->y_root);
	if (indx >= 0) {
		DndSiteRects *dropped_site = dnd->siteRects + indx;

		if (dropped_site->flags & DND_XDND_AWARE) {
			/* this is a DndSiteRect that has been constructed for a window
			 * that has a XdndAware property but no _SUN_DRAGDROP_INTEREST
			 */
			send_xdnd_drop(dnd, (Window)dropped_site->window, xb);
		}
		else {
			DndRect r;
			Dnd_site_desc sd;

			r.x = dropped_site->x;
			r.y = dropped_site->y;
			r.w = dropped_site->w;
			r.h = dropped_site->h;
			sd.nrects = 1;
			sd.rect = &r;
			sd.window = dropped_site->window;
			sd.site_id = dropped_site->site_id;
			sd.flags = dropped_site->flags;
			dnd->dropSite = sd;
			status = SendTrigger(dnd, info, xb,
							(int)win_data(dpy, (Window)dropped_site->window));
		}
	}
	else {
		if ((status = Verification(xb, dnd)) == DND_SUCCEEDED) {
			/* If drop site is within same process, optimize! */

			/* MULTI_DISPLAY: the notion "same process" is a little dangerous in
			 * multi-display-applications
			 */
			status = SendTrigger(dnd, info, xb,
									(int)win_data(dpy, dnd->dropSite.window));
		}
		else if (status == DND_XTERM) {
			/* we sent an artificial ButtonRelease and expect the
			 * xterm to perform selection requests against XdndSelection
			 * We want to give up the (two) selection as soon as and
			 * an xterm requests had a positive reply....
			 */
			status = DND_SUCCEEDED;
			dnd->was_xterm = TRUE;
		}
		else if (status == DND_XDND) {
			status = DND_SUCCEEDED;
		}
	}

  BreakOut:
	/* If the dnd pkg created a transient selection and the dnd operation
	 * failed or was aborted, free up the transient selection.
	 */
	if (status != DND_SUCCEEDED && dnd->transientSel) {
		xv_set(dnd_public, SEL_OWN, False, NULL);
		if (dnd->xdnd_owner) xv_set(dnd->xdnd_owner, SEL_OWN, FALSE, NULL);
	}

	if (dnd->siteRects) {
		xv_free(dnd->siteRects);
		dnd->siteRects = NULL;
	}

	return (status);
}

Xv_public int dnd_send_drop(Drag_drop dnd_public)
{
	int retval = DND_ERROR;

	/* we want to give subclasses a chance */
	xv_set(dnd_public, DND_SEND_DROP, &retval, NULL);
	return retval;
}


/* This ***new*** function - YES, Xv_public - can be used by a
 * 'preview receiver' to reject a drop....
 * Reference (erfihlwebfrygjbv)
 */
Xv_public void dnd_preview_reply(Event *ev, int reject)
{
	XClientMessageEvent *cm;
	Xv_opaque data[5];
	Window dragger;

	/* only allowed with a ACTION_DRAG_PREVIEW event */
	if (event_action(ev) != ACTION_DRAG_PREVIEW) return;
	cm = (XClientMessageEvent *)event_xevent(ev);
	if (! cm) return;

	/* check whether this is a **new** preview event:
	 * old events had data.l[4] == 0 or == DND_FORWARDED_FLAG;
	 */
	if (cm->data.l[4] == 0 || cm->data.l[4] == DND_FORWARDED_FLAG) {
		/* is old */
		return;
	}

	dragger = (Window)cm->data.l[4];

	data[0] = (Xv_opaque)reject;
	data[1] = XV_NULL;
	data[2] = XV_NULL;
	data[3] = XV_NULL;
	data[4] = XV_NULL;
	/* in the beginning we used _SUN_DRAGDROP_PREVIEW here, but then
	 * win_input.c complains about 'unexpected event type'
	 */
	/* Reference (jklvtrdgkhbegtr) */
	xv_send_message(event_window(ev), dragger, "_SUN_DRAGDROP_ACK", 32,
								data, (int)sizeof(data));
}

/* This ***new*** function - YES, Xv_public - can be used by a
 * 'preview receiver' to reject a drop unless the drag source supports
 * at least one of the named target atoms.
 * 
 * Reference (erfihlwebfrygjbv)
 */
Xv_public void dnd_reject_unless(Event *ev, Atom first, ...)
{
	va_list ap;
	Atom requested[20];
	int i, cnt = 0;
	XClientMessageEvent *xcl;
	Window sender;
	Atom act_type;
	int act_format;
	unsigned long items, left_to_be_read;
	unsigned char *bp;
	unsigned long j;
	Atom *offered;
	int reject = TRUE;

	/* only allowed with a ***new*** ACTION_DRAG_PREVIEW event */
	if (event_action(ev) != ACTION_DRAG_PREVIEW) return;
	xcl = (XClientMessageEvent *)event_xevent(ev);
	if (! xcl) return;

	/* check whether this is a **new** preview event:
	 * old events had data.l[4] == 0 or == DND_FORWARDED_FLAG;
	 */
	if (xcl->data.l[4] == 0 || xcl->data.l[4] == DND_FORWARDED_FLAG) {
		/* is old */
		return;
	}

	/* new preview events have the drag source window in data.l[4] ! */
	sender = xcl->data.l[4];
	requested[cnt++] = first;

	va_start(ap, first);
	while ((requested[cnt++] = va_arg(ap, Atom)));
	va_end(ap);

	/* Some drag sources set a _SUN_DRAGDROP_PREVIEW property on their
	 * window. The intention is for the "preview receiver" to have a
	 * (preliminary) list of "data format atoms" (usually a subset of
	 * the TARGETS).  Reference (khvertgkhbwerfv)
	 */
	if (XGetWindowProperty(xcl->display, sender,
				xcl->message_type, 0L, 1000L, FALSE, XA_ATOM, &act_type,
				&act_format, &items, &left_to_be_read,
				&bp) != Success)
	{
		return;
	}

	if (act_format != 32) return;
	if (act_type != XA_ATOM) return;

	/* this is the list of "data format atoms" that the drag source offers */
	offered = (Atom *)bp;

	for (j = 0; j < items; j++) {
		for (i = 0; i < cnt; i++) {
			if (offered[j] == requested[i]) {
				/* a matching atom found: we do NOT reject */
				reject = FALSE;
				break;
			}
		}
	}

	XFree(bp);

	if (reject) {
		/* send a rejection client message */
		dnd_preview_reply(ev, TRUE);
	}
}

static void process_data_atoms(Dnd_info *priv, Atom *atoms)
{
	unsigned long i, cnt;

	if (priv->basic_data_atoms) xv_free(priv->basic_data_atoms);
	priv->basic_data_atoms = NULL;
	priv->num_bda = 0;

	if (! atoms) return;
	if (! *atoms) return;

	cnt = 0;
	while (atoms[cnt]) cnt++;

	priv->basic_data_atoms = xv_alloc_n(Atom, cnt+1);
	priv->num_bda = cnt;
	for (i = 0; i < cnt; i++) {
		priv->basic_data_atoms[i] = atoms[i];
	}
}

static void process_data_names(Dnd_info *priv, char **names)
{
	unsigned i;
	unsigned long cnt;
    Xv_server server = XV_SERVER_FROM_WINDOW(priv->parent);

	if (priv->basic_data_atoms) xv_free(priv->basic_data_atoms);
	priv->basic_data_atoms = NULL;
	priv->num_bda = 0;

	if (! names) return;
	if (! *names) return;

	cnt = 0;
	while (names[cnt++]);

	priv->basic_data_atoms = xv_alloc_n(Atom, cnt);
	priv->num_bda = cnt-1;
	for (i = 0; i < priv->num_bda; i++) {
		priv->basic_data_atoms[i] = xv_get(server, SERVER_ATOM, names[i]);
	}
}

#define ADONE ATTR_CONSUME(*attrs);break

static int dnd_init(Xv_Window parent, Xv_drag_drop dnd_public,
									Attr_avlist avlist, int *u)
{
    Dnd_info			*dnd = NULL;
    Xv_dnd_struct		*dnd_object;
    Xv_opaque server;

    dnd = (Dnd_info *)xv_alloc(Dnd_info);
    dnd->public_self = dnd_public;
    dnd_object = (Xv_dnd_struct *)dnd_public;
    dnd_object->private_data = (Xv_opaque)dnd;

    dnd->parent = parent ? parent : xv_get(xv_default_screen, XV_ROOT);
    server = XV_SERVER_FROM_WINDOW(dnd->parent);

    dnd->atom[TRIGGER] = (Atom)xv_get(server,
				        			SERVER_ATOM, "_SUN_DRAGDROP_TRIGGER");
    dnd->atom[PREVIEW] = (Atom)xv_get(server,
									SERVER_ATOM, "_SUN_DRAGDROP_PREVIEW");
    dnd->atom[ACK] = (Atom)xv_get(server, SERVER_ATOM, "_SUN_DRAGDROP_ACK");
    dnd->atom[WMSTATE] = (Atom)xv_get(server, SERVER_ATOM, "WM_STATE");
    dnd->atom[INTEREST] =(Atom)xv_get(server,
									SERVER_ATOM, "_SUN_DRAGDROP_INTEREST");
	dnd->atom[STRING] = XA_STRING;
	dnd->atom[FILE_NAME] = xv_get(server, SERVER_ATOM, "FILE_NAME");
	dnd->atom[CALENDAR] = xv_get(server, SERVER_ATOM, "CALENDAR");
	dnd->atom[NOTIFY] = xv_get(server, SERVER_ATOM, "_DRA_SELECTION_NOTIFY");
	dnd->atom[PIXMAP] = XA_PIXMAP;
#ifdef NO_XDND
#else /* NO_XDND */
	dnd->atom[XdndAware] = (Atom)xv_get(server, SERVER_ATOM, "XdndAware");
	dnd->atom[XdndSelection] = (Atom)xv_get(server, SERVER_ATOM, "XdndSelection");
	dnd->atom[XdndEnter] = (Atom)xv_get(server, SERVER_ATOM, "XdndEnter");
	dnd->atom[XdndLeave] = (Atom)xv_get(server, SERVER_ATOM, "XdndLeave");
	dnd->atom[XdndPosition] = (Atom)xv_get(server, SERVER_ATOM, "XdndPosition");
	dnd->atom[XdndDrop] = (Atom)xv_get(server, SERVER_ATOM, "XdndDrop");
	dnd->atom[XdndFinished] = (Atom)xv_get(server, SERVER_ATOM, "XdndFinished");
	dnd->atom[XdndStatus] = (Atom)xv_get(server, SERVER_ATOM, "XdndStatus");
	dnd->atom[XdndActionCopy] = (Atom)xv_get(server, SERVER_ATOM, "XdndActionCopy");
	dnd->atom[XdndActionMove] = (Atom)xv_get(server, SERVER_ATOM, "XdndActionMove");
	dnd->atom[XdndActionLink] = (Atom)xv_get(server, SERVER_ATOM, "XdndActionLink");
	dnd->atom[XdndActionAsk] = (Atom)xv_get(server, SERVER_ATOM, "XdndActionAsk");
	dnd->atom[XdndActionPrivate] = (Atom)xv_get(server, SERVER_ATOM, "XdndActionPrivate");
	dnd->atom[XdndTypeList] = (Atom)xv_get(server, SERVER_ATOM, "XdndTypeList");
	dnd->atom[XdndActionList] = (Atom)xv_get(server, SERVER_ATOM, "XdndActionList");
	dnd->atom[XdndActionDescription] = (Atom)xv_get(server, SERVER_ATOM, "XdndActionDescription");
#endif /* NO_XDND */

    dnd->type = DND_MOVE;

    dnd->timeout.tv_sec = xv_get(DND_PUBLIC(dnd), SEL_TIMEOUT_VALUE);
    dnd->timeout.tv_usec = 0;

    return XV_OK;
}

static Xv_opaque dnd_set_avlist(Dnd dnd_public, Attr_attribute *avlist)
{
	Dnd_info *dnd = DND_PRIVATE(dnd_public);
	Attr_avlist attrs;

	for (attrs = avlist; *attrs; attrs = attr_next(attrs)) {
		switch (attrs[0]) {
			case DND_TYPE:
				dnd->type = (DndDragType) attrs[1];
				ADONE;
			case DND_CURSOR:
				dnd->cursor = (Xv_opaque) attrs[1];
				ADONE;
			case DND_X_CURSOR:
				dnd->xCursor = (Cursor) attrs[1];
				ADONE;
			case DND_ACCEPT_CURSOR:
				dnd->affCursor = (Xv_opaque) attrs[1];
				ADONE;
			case DND_ACCEPT_X_CURSOR:
				dnd->affXCursor = (Cursor) attrs[1];
				ADONE;
			case DND_REJECT_CURSOR:
				dnd->rejectCursor = (Xv_opaque) attrs[1];
				ADONE;
			case DND_REJECT_X_CURSOR:
				dnd->rejectXCursor = (Cursor) attrs[1];
				ADONE;
			case DND_TIMEOUT_VALUE:
				XV_BCOPY((struct timeval *)attrs[1], &(dnd->timeout),
						sizeof(struct timeval));
				ADONE;
			case DND_BASIC_DATA_NAMES:
				process_data_names(dnd, (char **)&attrs[1]);
				ADONE;
			case DND_BASIC_DATA_ATOMS:
				process_data_atoms(dnd, (Atom *)&attrs[1]);
				ADONE;
			case SEL_DRAGDROP_DONE:
				{
					Xv_Drawable_info *info;

					DRAWABLE_INFO_MACRO(dnd->parent, info);

					/* there **might** be a property from dnd_send_drop -
					 * actually, it should have been deleted in dnd_send_drop
					 * immediately BEFORE the trigger message has been sent....
					 */
					XDeleteProperty(xv_display(info), xv_xid(info),
							dnd->atom[PREVIEW]);
				}
				ADONE;
#ifdef NO_XDND
#else /* NO_XDND */
			case SEL_OWN:
				{
					int val;
					val = (int)attrs[1];
					if (! val) {
						/* about to give up ownership, maybe as a consequence
						 * of _SUN_DRAGDROP_DONE.
						 */
						if (dnd->xdnd_owner)
							xv_set(dnd->xdnd_owner, SEL_OWN, FALSE, NULL);
					}
				}
				/* do not consume it */
				break;
#endif /* NO_XDND */
			case DND_SEND_DROP:
				{
					int retval, *retvalptr = (int *)attrs[1];

					retval = internal_send_drop(dnd_public);
					if (retvalptr) *retvalptr = retval;
				}
				ADONE;

			case XV_END_CREATE:
				break;
			default:
				(void)xv_check_bad_attr(DRAGDROP, attrs[0]);
				break;
		}
	}

	return ((Xv_opaque) XV_OK);
}

static Xv_opaque dnd_get_attr(Dnd dnd_public, int *status,
									Attr_attribute attr, va_list args)
{
	Dnd_info *dnd = DND_PRIVATE(dnd_public);
	Xv_opaque value = 0;

	switch (attr) {
		case DND_TYPE:
			value = (Xv_opaque) dnd->type;
			break;
		case DND_CURSOR:
			value = (Xv_opaque) dnd->cursor;
			break;
		case DND_X_CURSOR:
			value = (Xv_opaque) dnd->xCursor;
			break;
		case DND_ACCEPT_CURSOR:
			value = (Xv_opaque) dnd->affCursor;
			break;
		case DND_ACCEPT_X_CURSOR:
			value = (Xv_opaque) dnd->affXCursor;
			break;
		case DND_REJECT_CURSOR:
			value = (Xv_opaque) dnd->rejectCursor;
			break;
		case DND_REJECT_X_CURSOR:
			value = (Xv_opaque) dnd->rejectXCursor;
			break;
		case DND_TIMEOUT_VALUE:
			value = (Xv_opaque) & dnd->timeout;
			break;
		case DND_BASIC_DATA_ATOMS:
			value = (Xv_opaque)dnd->basic_data_atoms;
			break;
		default:
			if (xv_check_bad_attr(DRAGDROP, attr) == XV_ERROR)
				*status = XV_ERROR;
			break;
	}

	return (value);
}

static int dnd_destroy(Dnd dnd_public, Destroy_status status)
{
	Dnd_info *dnd = DND_PRIVATE(dnd_public);

	if (status == DESTROY_CLEANUP) {
		SERVERTRACE((333, "%s(%ld)\n", __FUNCTION__, dnd));
		if (dnd->basic_data_atoms) xv_free(dnd->basic_data_atoms);

#ifdef NO_XDND
#else /* NO_XDND */
		if (dnd->xdnd_owner)
			xv_destroy(dnd->xdnd_owner);
#endif /* NO_XDND */

		if (dnd->siteRects) {
			xv_free(dnd->siteRects);
			/* It is possible that the dnd object will be destroyed before
			 * dnd_send_drop() returns.
			 */
			dnd->siteRects = NULL;
		}

		xv_free(dnd);
	}

	return (XV_OK);
}

typedef struct dnd_drop_site {
    Xv_sl_link           next;
    Xv_drop_site         drop_item;
} Dnd_drop_site;

static int SendACK(Selection_requestor sel_req, Event *ev)
{
	Xv_Server server = XV_SERVER_FROM_WINDOW(event_window(ev));

	if (dnd_is_local(ev)) {	/* flag set to True in local case */
		Attr_attribute dndKey = xv_get(server, SERVER_DND_ACK_KEY);

		xv_set(server, XV_KEY_DATA, dndKey, (long)True, NULL);
		return DND_SUCCEEDED;
	}
	else {	/* Remote case */
		char *data;
		int format;
		long length;

		xv_set(sel_req, SEL_SIMPLE_TYPE_NAME, "_SUN_DRAGDROP_ACK", NULL);
		data = (char *)xv_get(sel_req, SEL_DATA, &length, &format);
    	if (data) XFree(data);
		if (length == SEL_ERROR) {
			return DND_ERROR;
		}
		return DND_SUCCEEDED;
	}
}

Xv_public Xv_opaque dnd_decode_drop(Selection_requestor sel_req, Event *event)
{
	XClientMessageEvent *cM;
	Dnd_drop_site *site;


	if (!(event_action(event) == ACTION_DRAG_COPY ||
					event_action(event) == ACTION_DRAG_MOVE))
		return (DND_ERROR);

	if (! dnd_key) {
		dnd_key = xv_unique_key();
		dnd_transient_key = xv_unique_key();
		dnd_is_xdnd_key = xv_unique_key();
	}

	cM = (XClientMessageEvent *) event_xevent(event);

	if (cM->message_type != (Atom) xv_get(XV_SERVER_FROM_WINDOW(xv_get(sel_req,
									XV_OWNER)), SERVER_ATOM,
					"_SUN_DRAGDROP_TRIGGER"))
		return (DND_ERROR);

#ifdef NO_XDND
#else /* NO_XDND */
	xv_set(sel_req,
			XV_KEY_DATA, dnd_is_xdnd_key,
			(long)((event_flags(event) & DND_IS_XDND) != 0), NULL);
#endif /* NO_XDND */

	/* Remind ourself to send _SUN_DRAGDROP_DONE in dnd_done() */
	if (DND_IS_TRANSIENT(event))
		xv_set(sel_req, XV_KEY_DATA, dnd_transient_key, (long)True, NULL);

	/* Set the rank of the selection to the rank being used in
	 * the drag and drop transaction.
	 */
	xv_set(sel_req,
				SEL_RANK, cM->data.l[0],
				SEL_TIME, &event_time(event),
				NULL);

	/* If the acknowledgement flag is set, send an ack. */
	if (cM->data.l[4] & DND_ACK_FLAG) {
		if (SendACK(sel_req, event) == DND_ERROR) return DND_ERROR;
	}

	/* Find the drop site that was dropped on. */
	site = (Dnd_drop_site *) xv_get(event_window(event), WIN_ADD_DROP_ITEM);

	/* SUPPRESS 560 */
	while ((site = (Dnd_drop_site *) (XV_SL_SAFE_NEXT(site)))) {
		if ((long)xv_get(site->drop_item, DROP_SITE_ID) == (long)cM->data.l[3])
			return (site->drop_item);
	}

	return (DND_ERROR);
}

Xv_public void dnd_done(Selection_requestor sel_req)
{
	/* this is a little strange: the holy XView bible says that the
	 * application is supposed to call dnd_done when the whole dnd
	 * transaction has been performed, It says
	 * "The function informs the toolkit that the drag and drop operation
	 *    has been completed."
	 * 
	 * However, I can find nowhere (not in SELECTION_OWNER nor in DRAGDROP)
	 * any code that handles (or at least, recognizes) _SUN_DRAGDROP_DONE....
	 * There is something in TEXTSW - but this is, from the DND point of view,
	 * the application.
	 *
	 * Let's find a place to implement that (probably in SELECTION_OWNER)
	 * - it will be Reference (jgvesfvchjerwvj)
	 */

	if (xv_get(sel_req, XV_KEY_DATA, dnd_transient_key)) {
		Xv_window win = xv_get(sel_req, XV_OWNER);
		Display *dpy = XV_DISPLAY_FROM_WINDOW(win);
		Xv_server srv = XV_SERVER_FROM_WINDOW(win);

		xv_set(sel_req, XV_KEY_DATA, dnd_transient_key, (long)False, NULL);
		xv_set(sel_req, SEL_TYPE_NAME, "_SUN_DRAGDROP_DONE", NULL);

		sel_post_req_no_answer(sel_req);

		/* set for all properties 'avail = TRUE' */
    	xv_sel_free_property(srv, dpy, 0L);
	}

#ifdef NO_XDND
#else /* NO_XDND */
	/* this assumes that
	 * -   'sel_req' is the selection_requestor that already
	 *     did the dnd_decode_drop
	 * -   the owner of sel_req was the window with the hit drop site
	 * -   the XdndDrop event was sent to this window's frame
	 */

	if (xv_get(sel_req, XV_KEY_DATA, dnd_is_xdnd_key)) {
		Xv_window win = xv_get(sel_req, XV_OWNER);

		if (win) {
			Frame frame = xv_get(win, WIN_FRAME);
			Window_info *framepriv = WIN_PRIVATE(frame);

			if (framepriv->xdnd_source) {
				XClientMessageEvent cM;

				cM.type = ClientMessage;
				cM.display = (Display *)xv_get(frame, XV_DISPLAY);
				cM.format = 32;
				cM.message_type = xv_get(XV_SERVER_FROM_WINDOW(frame),
									SERVER_ATOM, "XdndFinished");
				cM.window = framepriv->xdnd_source;
				cM.data.l[0] = xv_get(frame, XV_XID);
				cM.data.l[1] = 1;
				cM.data.l[2] = xv_get(XV_SERVER_FROM_WINDOW(frame),
									SERVER_ATOM, "XdndActionCopy");
				cM.data.l[3] = 0;
				cM.data.l[4] = 0;
				SERVERTRACE((TLXDND, "sending XdndFinished\n"));
				DndSendEvent(cM.display, (XEvent *)&cM, "XdndFinished");
			}
		}
	}
	xv_set(sel_req, XV_KEY_DATA, dnd_is_xdnd_key, (long)FALSE, NULL);
#endif /* NO_XDND */
}
const Xv_pkg xv_dnd_pkg = {
    "Drag & Drop", ATTR_PKG_DND,
    sizeof(Xv_dnd_struct),
    SELECTION_OWNER,
    dnd_init,
    dnd_set_avlist,
    dnd_get_attr,
    dnd_destroy,
    NULL		/* BUG: Need find */
};
