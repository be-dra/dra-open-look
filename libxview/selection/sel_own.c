#ifndef lint
#ifdef SCCS
static char     sccsid[] = "@(#)sel_own.c 1.28 91/04/30 DRA $Id: sel_own.c,v 4.67 2026/12/06 21:18:24 dra Exp $";
#endif
#endif

/*
 *	(c) Copyright 1990 Sun Microsystems, Inc. Sun design patents
 *	pending in the U.S. and foreign countries. See LEGAL NOTICE
 *	file for terms of the license.
 */


#include <xview_private/i18n_impl.h>
#include <xview_private/sel_impl.h>
#include <xview_private/svr_impl.h>
#include <xview_private/win_info.h>
#include <xview/window.h>
#include <X11/Xproto.h>
#ifdef SVR4
#include <stdlib.h>
#endif  /* SVR4 */

static int (*OldErrorHandler)(Display *, XErrorEvent *);
Xv_private_data XContext  reqCtx;

static void SelLoseOwnership(Sel_owner_info *sel_owner, int from_sel_clear)
{
	struct timeval time;

	/*
	 * If we are processing a transaction now, don't lose the ownership
	 * until we are done.
	 */
	if (sel_owner->status & SEL_BUSY) {
		sel_owner->status |= SEL_LOSE;
		return;
	}

	/*
	 * Compatibility routine between the old and the new selection packages.
	 * When the textsw is converted to use the new selection package, this
	 * routine can be deleted.
	 */
	xv_sel_free_compat_data(sel_owner->dpy, sel_owner->selection);

	if (! from_sel_clear) {
		/* after a SelectionClear event, this is not necessary */
		XSetSelectionOwner(sel_owner->dpy, sel_owner->selection, None,
										sel_owner->time);
	}

	/*
	 * Set the time to zero so that when we become the selection owner
	 * again we get the correct time.
	 */
	time.tv_sec = 0;
	time.tv_usec = 0;
	xv_set(sel_owner->public_self, SEL_TIME, &time, NULL);

	sel_owner->time = 0;
	sel_owner->own = FALSE;

	XDeleteContext(sel_owner->dpy, sel_owner->xid, selCtx);

	if (sel_owner->lose_proc != NULL)
		(*sel_owner->lose_proc) (sel_owner->public_self);
}

static void RegisterSelClient(Sel_owner_info *owner, int flag)
{
	Sel_client_info *clientInfo, *infoPtr;
	Display *dpy = owner->dpy;
	static XContext clientCtx = 0;

	if (clientCtx == 0)
		clientCtx = XUniqueContext();

	if (XFindContext(dpy, DefaultRootWindow(dpy), clientCtx,
					(caddr_t *) & clientInfo)) {

		if (flag == SEL_DELETE_CLIENT)
			return;
		clientInfo = xv_alloc(Sel_client_info);

		if (clientInfo == NULL)
			return;

		clientInfo->client = owner;
		clientInfo->next = NULL;

		(void)XSaveContext(dpy, DefaultRootWindow(dpy), clientCtx,
				(caddr_t) clientInfo);
		return;
	}

	infoPtr = clientInfo;

	do {
		if (infoPtr->client == NULL) {
			if (infoPtr->next == NULL)
				break;
			infoPtr = infoPtr->next;
			continue;
		}

		/*
		 * If we are deleting a client from the list, set client to NULL.
		 */
		if ((infoPtr->client->xid == owner->xid)
				&& (infoPtr->client->selection == owner->selection)
				&& (flag == SEL_DELETE_CLIENT)) {
			infoPtr->client = NULL;
			return;
		}

		/*
		 * If there is another client in this process that is the selection owner;
		 * make it lose the ownership and occupy the list space. XSelectionClear
		 * event is distributed per process not per window.
		 */
		if ((infoPtr->client->selection == owner->selection) &&
				(flag == SEL_ADD_CLIENT)) {

			if (infoPtr->client->xid != owner->xid) {
				/* only lose ownership if you actually own the selection */
				if (infoPtr->client->own) {
					SelLoseOwnership(infoPtr->client, FALSE);
				}
			}

			infoPtr->client = owner;
			return;

		}
		if (infoPtr->next == NULL)
			break;
		infoPtr = infoPtr->next;
	} while (1);

	/*
	 * Go over the list one more time to fill-in the empty spaces. This list
	 * should stay pretty small, so looping over it should not effect the
	 * performance (not too much).
	 */
	infoPtr = clientInfo;
	do {
		if (infoPtr->client == NULL) {
			if (flag != SEL_DELETE_CLIENT)
				infoPtr->client = owner;
			return;
		}
		if (infoPtr->next == NULL)
			break;
		infoPtr = infoPtr->next;
	} while (1);

	if (flag == SEL_ADD_CLIENT) {
		infoPtr->next = xv_alloc(Sel_client_info);

		if (infoPtr->next == NULL)
			return;
		infoPtr = infoPtr->next;
		infoPtr->client = owner;
		infoPtr->next = NULL;
	};
}

static int sel_set_ownership(Sel_owner_info *sel_owner)
{
	Atom seln;
	Sel_owner_info *owner;
	Selection_owner sel_owner_public;
	struct timeval *time;
	Time lastEventTime;
	Xv_window parent;
	Xv_server srv;

	sel_owner_public = SEL_OWNER_PUBLIC(sel_owner);
	parent = xv_get(sel_owner_public, XV_OWNER);
	srv = XV_SERVER_FROM_WINDOW(parent);

	/* Get the selection rank  */
	seln = xv_get(sel_owner_public, SEL_RANK);

	owner = xv_sel_set_selection_data(sel_owner->dpy, seln, sel_owner);

	/* get the time;if it hasn't been set, set it */
	time = (struct timeval *)xv_get(sel_owner_public, SEL_TIME);

	owner->time = xv_sel_cvt_timeval_to_xtime(time);
#ifdef BEFORE_DRA_CHANGED
	/* this is a misnomer: it should be called 'fetch_new_server_time'
	 * instead of 'xv_sel_get_last_event_time' because it actually writes
	 * a property and waits for the PropertyNotify....
	 */
	lastEventTime = xv_sel_get_last_event_time(sel_owner->dpy, sel_owner->xid);
#else /* BEFORE_DRA_CHANGED */
	if (owner->time == 0) {
		owner->time = xv_sel_get_last_event_time(srv, sel_owner->dpy,
												sel_owner->xid, FALSE);
	}
	lastEventTime = server_get_timestamp(srv);
#endif /* BEFORE_DRA_CHANGED */

	if (owner->time == (Time) 0 || owner->time < lastEventTime) {
		struct timeval tv;

		owner->time = lastEventTime;
		xv_sel_cvt_xtime_to_timeval(owner->time, &tv);
		xv_set(sel_owner_public, SEL_TIME, &tv, NULL);
	}

	if (seln != None) {
		/* Become the selection owner */
		XSetSelectionOwner(owner->dpy, seln, owner->xid, owner->time);
		if (XGetSelectionOwner(owner->dpy, seln) != owner->xid) {
			struct timeval tv;

			/* this can only mean "owner->time too old" */
			owner->time = xv_sel_get_last_event_time(srv, sel_owner->dpy,
														sel_owner->xid, TRUE);

			xv_sel_cvt_xtime_to_timeval(owner->time, &tv);
			xv_set(sel_owner_public, SEL_TIME, &tv, NULL);

			/* try again */
			XSetSelectionOwner(owner->dpy, seln, owner->xid, owner->time);
			if (XGetSelectionOwner(owner->dpy, seln) != owner->xid) {
				xv_error((Xv_opaque) owner,
						ERROR_STRING, XV_MSG("Selection ownership failed"),
						ERROR_PKG, SELECTION,
						NULL);

				XDeleteContext(owner->dpy, seln, selCtx);
				owner->own = FALSE;

				return XV_ERROR;
			}
		}
		owner->own = TRUE;

		RegisterSelClient(owner, SEL_ADD_CLIENT);
	}

	return XV_OK;
}


static void SetupPropInfo(Sel_owner_info *sel)
{
	unsigned long bytesafter;
	unsigned char *prop;
	unsigned long length;
	int format;
	Atom target;

	if (!sel->propInfo) {
		sel->propInfo = xv_alloc(Sel_prop_info);
		sel->propInfoDataAlloced = FALSE;
	}
    else {
    	if (sel->propInfoDataAlloced && sel->propInfo->data) {
			xv_free(sel->propInfo->data);
			sel->propInfo->data = XV_NULL;
		}
	}

	if (sel->status & SEL_LOCAL_PROCESS) {
		int index = sel->req_info->typeIndex;

    	if (sel->propInfoDataAlloced && sel->propInfo->data) {
			xv_free(sel->propInfo->data);
			sel->propInfo->data = XV_NULL;
		}

		/* sel_req always allocates in typeTbl ... */
		*sel->propInfo = *sel->req_info->typeTbl[index].propInfo;
		/* ... but I am not allowed to free that *sel->propInfo->data */
		sel->propInfoDataAlloced = FALSE;
		return;
	}

	if (XGetWindowProperty(sel->dpy, sel->req->rq_requestor,
					sel->req->rq_property, 0L, 1000000L,
					False, (Atom) AnyPropertyType, &target, &format,
					&length, &bytesafter, &prop) != Success)
		xv_error(sel->public_self,
				ERROR_STRING, XV_MSG("XGetWindowProperty Failed"),
				ERROR_PKG, SELECTION,
				NULL);

	sel->propInfoDataAlloced = TRUE;
	sel->propInfo->data = (Xv_opaque) prop;
	sel->propInfo->format = format;
	sel->propInfo->length = length;
	sel->propInfo->type = target;

	if (prop != NULL && length != 0)
		sel->propInfo->typeName =
				xv_sel_atom_to_str(sel->dpy, target, sel->xid);
}

/* True = success, False = failure */
Xv_public Bool sel_convert_proc( Selection_owner sel_owner_public,
		Atom *type, Xv_opaque *data, unsigned long *length, int *format)
{
	Sel_item_info *ip;
	Sel_owner_info *sel_owner = SEL_OWNER_PRIVATE(sel_owner_public);

	for (ip = sel_owner->first_item; ip; ip = ip->next) {
		if (ip->type == *type) {
			*data = ip->data;
			*length = ip->length;
			*format = ip->format;
			*type = ip->reply_type;
			return TRUE;
		}
	}

	/*
	 * If type is TARGETS, we should return a list of atoms representing
	 * the targets for which an attempt to convert the current selection
	 * will succeed.
	 */
	if (*type == sel_owner->atomList->targets) {
		Atom *atomList;

		unsigned long i, count;

		for (count = 0, ip = sel_owner->first_item; ip; ip = ip->next, count++);

		atomList = xv_alloc_n(Atom, count+3);

		for (i = 0, ip = sel_owner->first_item; ip; ip = ip->next) {
			atomList[i++] = ip->type;
		}
		/* Now, add in the TARGETS and TIMESTAMP */
		atomList[i++] = sel_owner->atomList->targets;
		atomList[i++] = sel_owner->atomList->timestamp;
		atomList[i++] = sel_owner->atomList->multiple;

		*format = 32;
		*data = (Xv_opaque) atomList;
		sel_owner->to_be_freed = atomList;
		*length = i;
		*type = XA_ATOM;
		return TRUE;
	}

	return FALSE;
}

static void SetupReplyEvent(XSelectionEvent *replyEvent,
							XSelectionRequestEvent *reqEvent)
{
    replyEvent->type = SelectionNotify;
    replyEvent->display = reqEvent->display;
    replyEvent->requestor = reqEvent->requestor;
    replyEvent->selection = reqEvent->selection;
    replyEvent->property = reqEvent->property;
    replyEvent->target = reqEvent->target;
    replyEvent->time = reqEvent->time;
}

static void SelClean(Sel_owner_info *owner)
{
	XWindowAttributes winAttr;
	Requestor *req;

	/*
	 * If we were asked to lose the selection ownership while
	 * we were processing, lose the selection ownership.
	 */
	if (owner->status & SEL_LOSE) {
		owner->status = 0;
		SelLoseOwnership(owner, FALSE);
	}
	if (owner->req == NULL)
		return;
	/*
	 * If the requestor is dead, free and exit.
	 */
	if (!(owner->status & SEL_INTERNAL_ERROR)) {
		/*
		 * If we have added PropertyChangeMask to the win, reset the mask to
		 * it's original state.
		 */
		if (owner->status & SEL_ADD_PROP_NOTIFY) {
			unsigned int mask;

			mask = PropertyChangeMask;
			XGetWindowAttributes(owner->dpy, owner->req->rq_requestor,&winAttr);

			XSelectInput(owner->dpy, owner->req->rq_requestor,
					(long)(winAttr.your_event_mask & (~mask)));
		}
	}

	owner->status = 0;

	if (XFindContext(owner->dpy, owner->req->rq_property, reqCtx,
					(caddr_t *) & req) != XCNOENT)
		XDeleteContext(owner->dpy, owner->req->rq_property, reqCtx);

	XFree((char *)owner->req);
	owner->req = NULL;
}

static void do_refuse(XSelectionEvent *reply, Sel_owner_info *owner)
{
	reply->property = None;
	XSendEvent(reply->display, reply->requestor, False, 0L, (XEvent *)reply);
	if (owner) SelClean(owner);
}

/* return the timestamp the owner used to acquire ownership. */
static void ReplyTimestamp(Sel_owner_info *owner, Atom *replyType, char **replyBuff, unsigned long *length, int *format)
{
    *replyBuff = ( char *) xv_malloc( sizeof( Time ) );
    *replyBuff = (char *) &owner->time;
    *replyType = owner->atomList->integer;
    *length = 1;
    *format = 32;
}


/*
 * the owner sends a property of type INCR in response to any target that
 * results in selection data.
 */
static void SendIncrMessage( Sel_owner_info *sel)
{
	long size;
	char *propData;
	Requestor *incrReq;

	/* We are setting the size to a lower bound on the number of bytes of
	 * data in the selection.
	 */
	if (sel->req->rq_incr)
		/*
		 * If the user has decided to send the data in increments, the
		 * selection->req->data should be the size.
		 */
		propData = (char *)sel->req->rq_data;
	else {
		size = sel->req->rq_bytelength;
		propData = (char *)&size;
	}


	/*
	 * If this is INCR from a multiple request; we need to call the
	 * user defined convert_proc with format set to SEL_MULTIPLE.
	 */
	if (sel->req->rq_multiple)
		sel->req->rq_format = SEL_MULTIPLE;

	XChangeProperty(sel->dpy, sel->req->rq_requestor,
			sel->req->rq_property, sel->atomList->incr,
			32, PropModeReplace, (unsigned char *)propData, 1);

	sel->req->rq_numIncr++;


	if (sel->req->rq_numIncr == 1)
		sel->req->rq_incrPropList = xv_alloc(Atom);
	else
		sel->req->rq_incrPropList =
				(Atom *) xv_realloc((char *)sel->req->rq_incrPropList,
				(size_t)(sel->req->rq_numIncr * sizeof(Atom)));

	sel->req->rq_incrPropList[sel->req->rq_numIncr - 1] = sel->req->rq_property;

	if (reqCtx == 0)
		reqCtx = XUniqueContext();

	incrReq = xv_alloc(Requestor);

	XV_BCOPY((char *)sel->req, (char *)incrReq, sizeof(Requestor));

	(void)XSaveContext(sel->dpy, (Window) incrReq->rq_property, reqCtx,
			(caddr_t) incrReq);
}

static int DoConversion(Sel_owner_info *selection, Atom target, Atom property,
							int multipleIndex, int *sendEventReqPtr, XEvent *ev)
{
	Xv_window parent;
	Xv_server srv;
	Atom replyType;
	char *replyBuff;
	unsigned long length;
	int format = 0;
	unsigned long svr_max_req_size;
	int change_property = TRUE;


	selection->req->rq_property = property;

	if (target == selection->atomList->timestamp) {
		ReplyTimestamp(selection, &replyType, &replyBuff, &length, &format);
		selection->req->rq_type = replyType;
		selection->req->rq_target = target;
		goto Done;
	}

	replyType = target;

	/*
	 * set the length to the max_server-buffer size; set the format to
	 * indicate the beginning or end of a multiple conversion.
	 * MAX_SEL_BUF_SIZE returns the size in long words. hence the
	 * multiplication by 4 to convert the size to bytes.
	 * MAX_SEL_BUFF_SIZE = XMaxRequestSize, und das sind '4-byte units' !!
	 */

	svr_max_req_size = (MAX_SEL_BUFF_SIZE(selection->dpy) << 2) - 100;

	length = svr_max_req_size;
	format = multipleIndex;


	/*
	 * Run the user defined convert proc.
	 */
	if (!sel_wrap_convert_proc(selection->public_self, &replyType,
					(Xv_opaque *)&replyBuff, &length, &format)) {
		return (FALSE);
	}

	/*
	 * If the user defined convert proc has set the incr to TRUE,
	 * send data in increments.
	 */
	if (replyType == selection->atomList->incr)
		selection->req->rq_incr = TRUE;

	selection->req->rq_target = target;
	selection->req->rq_bytelength = BYTE_SIZE(length, format);
	selection->req->rq_offset = 0;
	selection->req->rq_format = format;
	selection->req->rq_type = replyType;
	selection->req->rq_data = (char *)replyBuff;
	/*
	 * If the data size is bigger than the server's maximum_request_size
	 * send the data in increments or if the selection owner has explicitly
	 * asked for incremental transfer; do incr
	 */


	if ((selection->req->rq_bytelength > svr_max_req_size)
		|| selection->req->rq_incr)
	{
		XWindowAttributes winAttr;
		int status;


		status = xv_sel_add_prop_notify_mask(selection->dpy,
				selection->req->rq_requestor, &winAttr);

		if (status)
			selection->status |= SEL_ADD_PROP_NOTIFY;

		SendIncrMessage(selection);
		selection->req->rq_incr = FALSE;

		return SEL_INCREMENT;
	}
	/*
	 * Successfully converted none incremental data.
	 * Cleanup!!
	 * NOTE: The application is responsible for deallocating replyBuff.
	 */
	if (target == selection->atomList->timestamp)
		XFree((char *)replyBuff);

  Done:


	parent = xv_get(selection->public_self, XV_OWNER);
	srv = XV_SERVER_FROM_WINDOW(parent);

#ifdef DESCRIPTION_OF_SELECTION_OPTIMIZATION
	A "normal" elementary, non-MULTIPLE, non-INCR selection transfer requires
	seven network pakets:

               Requestor               X-Server             Owner
	Packet 1.  XConvertSelection ------>            
	Packet 2.                              ----> SelectionRequest
	Packet 3.                                  <----       XChangeProperty
	Packet 4.                                  <----       XSendEvent
	Packet 5.  SelectionNotify <-------
	Packet 6.  XGetWindowProperty ----->  
	Packet 7.           reply     <-----

	XConvertSelection has a few parameters: window, selection, target, property.
	The only parameter that is under the full control of the requestor
	is the property. XView usually uses atoms like XV_SELECTION0 etc for
	the property. The idea is to have "special" names to use as the property
	that indicate special demands to the selection owner.

	1. _DRA_NO_ANSWER: there are targets where the requestor is not interested
	   in data - and maybe NOT EVEN interested in the success or missuccess
	   (an example is _SUN_SELECTION_END - what are you going to do if
	   the selection owner does not understand that ?)

	   Convention: if the property is set to _DRA_NO_ANSWER, absolutely
	               no answer is requested - only Packets 1 and 2 will 
				   be sent.

	2. _DRA_SELECTION_NOTIFY: there are targets where the answer has 
	   format 32 and length 0, 1 or 2 (_OL_SELECTION_IS_WORD, _SUN_DRAGDROP_ACK,
	   _SUN_SELN_IS_READONLY, _SUN_ENUMERATION_COUNT etc)
	   or format 16 and length <= 7

	   Convention: if the property is set to _DRA_SELECTION_NOTIFY, the
	               resulting data are not transferred via the property and a 
	               SelectionNotify event, but via a ClientMessage as follows:

				   window:        requestor
				   message_type: _DRA_SELECTION_NOTIFY

				   format:       32
				   data.l[0] = selection
				   data.l[1] = target
				   data.l[2] = type
				   data.l[3] = value
				   data.l[4] = 0                 unused

				or format:       16
				   data.s[0] = selection
				   data.s[1] = target
				   data.s[2] = type
				   data.s[3] = value[0]
				   data.s[4] = value[1]
				   ...
				   data.s[9] = value[6]

	   NOTE that this assumes that atoms (selection, target, type) are small
	        enough to fit in a short variable. [[ I have never seen an atom
			with a value >= 1000]].
	   This will save three packets: one from XChangeProperty and
	   two from XGetWindowProperty

#endif /* DESCRIPTION_OF_SELECTION_OPTIMIZATION */

	if (property == xv_get(srv, SERVER_ATOM, "_DRA_NO_ANSWER")) {
		/* as an indication for the requestor */
		ev->xselection.target = property;
		if (sendEventReqPtr) {
			*sendEventReqPtr = FALSE; 
		}
		change_property = FALSE;
	}
	else if (property == xv_get(srv, SERVER_ATOM, "_DRA_SELECTION_NOTIFY")) {
		XClientMessageEvent cM;
		unsigned long i;

		cM.type = ClientMessage;
		cM.message_type = property;
		cM.window = ev->xselection.requestor;
		cM.format = format;
		memset(cM.data.b, 0, sizeof(cM.data.b));

		/* the requestor believed that this is a request for a
		 * "simple target", meaning that the result has
		 *  length <= 2 and format 32 or
		 *  length <= 7 and format 16.
		 * We check this:
		 */
		if (length <= 2L && format == 32) {
			long *v = (long *)selection->req->rq_data;

			/* now, we do not write the "result" into a property and
			 * then send a SelectionNotify event -
			 * instead, we pack everything into a client message
			 * and then send this ClientMessage event.
			 *
			 * Note that we can do this ONLY when the requestor
			 * explicitely asked for it using _DRA_SELECTION_NOTIFY
			 * because he must be prepared for this client message.
			 */
			cM.data.l[0] = ev->xselection.selection;
			cM.data.l[1] = ev->xselection.target;
			cM.data.l[2] = selection->req->rq_type;
			for (i = 0; i < length; i++) cM.data.l[i+3] = v[i];
			XSendEvent(selection->dpy, ev->xselection.requestor, False, 0L,
										(XEvent *)&cM);
			change_property = FALSE;
			if (sendEventReqPtr) {
				*sendEventReqPtr = FALSE; 
			}
		}
		else if (length <= 7L && format == 16) {
			short *v = (short *)selection->req->rq_data;

			/* now, we do not write the "result" into a property and
			 * then send a SelectionNotify event -
			 * instead, we pack everything into a client message
			 * and then send this ClientMessage event.
			 *
			 * Note that we can do this ONLY when the requestor
			 * explicitely asked for it using _DRA_SELECTION_NOTIFY 
			 * because he must be prepared for this client message.
			 */
			cM.data.s[0] = ev->xselection.selection;
			cM.data.s[1] = ev->xselection.target;
			cM.data.s[2] = selection->req->rq_type;
			for (i = 0; i < length; i++) cM.data.s[i+3] = v[i];
			XSendEvent(selection->dpy, ev->xselection.requestor, False, 0L,
										(XEvent *)&cM);
			change_property = FALSE;
			if (sendEventReqPtr) {
				*sendEventReqPtr = FALSE; 
			}
		}
	}

	if (change_property) {
		/*
		 * Place the data resulting from the selection conversion into the
		 * specified property on the requestor window.
		 */
		XChangeProperty(selection->dpy, selection->req->rq_requestor,
				selection->req->rq_property, selection->req->rq_type,
				format, PropModeReplace, (unsigned char *)replyBuff,
				(int)length);

		/* In earlier versions this function didn't have the parameters
		 * sendEventReqPtr and ev. The purpose was for targets like
		 * INSERT_SELECTION we wanted to answer the INSERT_SELECTION request
		 * (including the sending of the selection notify event) and then
		 * be able to do the "real processing" from within the done procedure.
		 * In this way we avoided problems like timeout from the INSERT_SELECTION
		 * request.
		 * Note that this is working only for non-MULTIPLE requests.
		 *
		 * Reference [jklewhfvbhkwegfv]
		 */
		if (sendEventReqPtr) {
			ev->xselection.property = selection->req->rq_property;
			*sendEventReqPtr = FALSE; 
			XSendEvent(selection->dpy, ev->xselection.requestor, False,
						(unsigned long)NULL, ev);
		}
	}

	if (selection->done_proc) {
		(*selection->done_proc) (selection->public_self,
				(Xv_opaque) selection->req->rq_data, target);

		selection->to_be_freed = NULL;
	}
	if (selection->to_be_freed) xv_free(selection->to_be_freed);
	selection->to_be_freed = NULL;

	return TRUE;
}

static int HandleMultipleReply(Sel_owner_info *seln)
{
	atom_pair *atomPair;
	unsigned long bytesafter;
	unsigned char *prop;
	unsigned long length;
	int format;
	Atom acttype;
	int byteLen, set = 0;
	int ret, multipleIndex = SEL_MULTIPLE, firstTarget = 1;


	/*
	 * The contents of the property named in the request is a list
	 * of atom pairs, the first atom naming a target, and the second
	 * naming a property. Do not delete the data. The requestor needs to
	 * access this data.
	 */

	if (XGetWindowProperty(seln->dpy, seln->req->rq_requestor,
					seln->req->rq_property, 0L, 1000000L,
					False, (Atom) AnyPropertyType, &acttype, &format,
					&length, &bytesafter, &prop) != Success)
	{
		xv_error(seln->public_self,
				ERROR_STRING, XV_MSG("XGetWindowProperty Failed"),
				ERROR_PKG, SELECTION,
				NULL);
		return FALSE;
	}

	if (format != 32) {
		xv_error(seln->public_self,
				ERROR_STRING, XV_MSG("Format of MULTIPLE prop must be 32"),
				ERROR_PKG, SELECTION,
				NULL);
		return FALSE;
	}

	if (acttype != seln->atomList->atom_pair) {
		xv_error(seln->public_self,
				ERROR_STRING, XV_MSG("MULTIPLE prop must have type ATOM_PAIR"),
				ERROR_PKG, SELECTION,
				NULL);
		return FALSE;
	}

	byteLen = BYTE_SIZE(length, format) / sizeof(atom_pair);

	for (atomPair = (atom_pair *) prop; byteLen; atomPair++, byteLen--) {
		if (firstTarget) {
			multipleIndex = SEL_BEGIN_MULTIPLE;
			firstTarget = 0;
		}

		if (!(byteLen - 1))
			multipleIndex = SEL_END_MULTIPLE;

		ret = DoConversion(seln, atomPair->target, atomPair->property,
				multipleIndex, NULL, NULL);
		if (!ret) {
			/*
			 * Replace in the MULTIPLE property any property atoms for targets
			 * it failed to convert with None.
			 */
			atomPair->property = None;
			set = TRUE;
		}
		multipleIndex = SEL_MULTIPLE;
	}


	/*
	 * We have replaced in the MULTIPLE property any property atoms for
	 * targets it failed to convert with None.
	 */
	if (set)
		XChangeProperty(seln->dpy, seln->req->rq_requestor, seln->property,
				acttype, format, PropModeReplace, prop, (int)length);

	XFree((char *)prop);
	return TRUE;
}

static int OwnerHandleReply(Sel_owner_info *owner, XSelectionEvent *replyEvent,
						int *sendEventReqPtr)
{
	/*
	 * We are going to a busy state.
	 */
	owner->status |= SEL_BUSY;

	/* Handle MULTIPLE target */
	if (owner->req->rq_target == owner->atomList->multiple) {
		owner->req->rq_multiple = TRUE;
		if (! HandleMultipleReply(owner)) {
			/* bad MULTIPLE request */
			replyEvent->property = None;
			return FALSE;
		}
	}
	else {	/* Handle normal */
		replyEvent->property = None;
		if (DoConversion(owner, owner->req->rq_target, owner->req->rq_property, 0,
							sendEventReqPtr, (XEvent *)replyEvent))
		{
			replyEvent->property = owner->req->rq_property;
			return TRUE;
		}
		else {
			return FALSE;
		}
	}
	return TRUE;
}

static int SendIncr(Sel_owner_info *seln)
{
	Requestor *req;
	int size;
	unsigned long svr_max_req_size;


	req = seln->req;
	svr_max_req_size = (MAX_SEL_BUFF_SIZE(seln->dpy) << 2) - 100;



	size = ((req->rq_bytelength - req->rq_offset) > svr_max_req_size) ?
			svr_max_req_size : (req->rq_bytelength - req->rq_offset);


	XChangeProperty(seln->dpy, req->rq_requestor, req->rq_property,req->rq_type,
			req->rq_format, PropModeReplace,
			(unsigned char *)&req->rq_data[req->rq_offset],
			(size / (req->rq_format >> 3)));

	if (sizeof(size) != sizeof(seln)) {
		/* 64bit-appl: size / (req->format>>3)  is WRONG for format = 32 */
		if (req->rq_format == 32) {
			fprintf(stderr, "%s-%d: wrong length calculation, aborting\n",
					__FILE__, __LINE__);
			abort();
		}
	}

	req->rq_offset += size;

	/*
	 * If the selection owner has explicitly asked for incremental data
	 * transfer; execute the passed-in convert routine again.
	 */
	if (req->rq_incr) {
		unsigned long length;

		/*
		 * Set the length to max buffer size and Run the convert proc.
		 */
		length = svr_max_req_size;

		req->rq_type = req->rq_target;

		/*
		 * If this is INCR from a multiple request; we need to call the
		 * user defined convert_proc with format set to SEL_MULTIPLE.
		 */
		if (req->rq_multiple)
			req->rq_format = SEL_MULTIPLE;

		if (!sel_wrap_convert_proc(seln->public_self, &req->rq_type,
					(Xv_opaque *) & req->rq_data, &length, &req->rq_format)) {

			/*
			 * REMINDER: The return value needs to be changed!
			 */
			return TRUE;
		}

		/* The client selection owners are required to set the length to
		 * zero, after the completion of data conversion.
		 */
		req->rq_bytelength = BYTE_SIZE(length, req->rq_format);
		req->rq_offset = 0;
	}

	if (!(req->rq_bytelength - req->rq_offset))
		return (TRUE);

	return (FALSE);
}

/*
 * Handle incremental data transfer.
 */
Xv_private int xv_sel_handle_incr(Sel_owner_info *selection, Xv_server srv)
{
	XEvent event;
	int endTransfer = FALSE;
	unsigned long length;
	unsigned long svr_max_req_size;
	Requestor *req;
	Sel_incr_context ic;

	req = selection->req;
	req->rq_type = req->rq_target;

	/*
	 * If the selection owner has choosen to send the data in increments,
	 * call it's convert proc to get the data.
	 */

	if (req->rq_incr) {
		svr_max_req_size = (MAX_SEL_BUFF_SIZE(selection->dpy) << 2) - 100;
		length = svr_max_req_size;
		if (!sel_wrap_convert_proc(selection->public_self, &req->rq_type,
						(Xv_opaque *)&req->rq_data, &length, &req->rq_format))
			return FALSE;

		req->rq_bytelength = BYTE_SIZE(length, req->rq_format);
		req->rq_offset = 0;
	}

	ic.server = srv;
	ic.wmprot = xv_get(srv, SERVER_WM_PROTOCOLS);
	ic.wmtf = xv_get(srv, SERVER_WM_TAKE_FOCUS);
	ic.wmhints = xv_get(srv, SERVER_ATOM, "WM_HINTS");
	ic.olbusy = xv_get(srv, SERVER_ATOM, "_OL_WIN_BUSY");
	ic.cancel = xv_get(srv, SERVER_ATOM, "INCR");
	ic.property = req->rq_property;
	ic.time = req->rq_time;
	ic.checkedEventType = 0;
	/* Wait for PropertyNotify with stat==Delete */
	ic.prop_state = PropertyDelete;
	ic.requestor = selection->req->rq_requestor;
	ic.is_cancelled = FALSE;
	ic.stop_seen = FALSE;
	/*
	 * The requestor should start the transfer process by deleting the
	 * (type==INCR) property forming the reply to the selection.
	 * Here, we block for PropertyNotify event and process the data transfer.
	 */
	while (1) {
		if (xv_sel_block_incr(selection->dpy, &event, req->rq_timeout, &ic)) {
			if (ic.is_cancelled) {
				if (selection->done_proc)
					(*selection->done_proc) (selection->public_self,
						(Xv_opaque) selection->req->rq_data, req->rq_target);
				return FALSE;
			}

			if (endTransfer) break;
			endTransfer = SendIncr(selection);
		}
		else {
			/*
			 * If timedout call the owner done_proc.
			 */

			if (selection->done_proc)
				(*selection->done_proc) (selection->public_self,
						(Xv_opaque) selection->req->rq_data, req->rq_target);

			return FALSE;
		}
	}

	/*
	 * We are now done sending all the data.
	 * Finish the transaction by sending zero-length data to the requestor.
	 */
	if (selection->status & SEL_INTERNAL_ERROR)
		return FALSE;

	SERVERTRACE((355, "%s: terminating 0 size property\n", __FUNCTION__));
	XChangeProperty(selection->dpy, selection->req->rq_requestor,
			selection->req->rq_property, selection->req->rq_type,
			selection->req->rq_format, PropModeReplace,
			(unsigned char *)NULL, 0);

	if (selection->done_proc)
		(*selection->done_proc) (selection->public_self,
				(Xv_opaque) selection->req->rq_data, req->rq_target);

	return TRUE;
}

static void OwnerProcessIncr(Sel_owner_info *sel)
{
	int i;
	Requestor *req;
	int numIncr = sel->req->rq_numIncr;

	for (i = 0; i < numIncr; i++) {
		if (sel->req->rq_incrPropList[i] != 0) {
			if (XFindContext(sel->dpy, sel->req->rq_incrPropList[i],
							reqCtx, (caddr_t *) & req))
				continue;

			req->rq_incrPropList = sel->req->rq_incrPropList;
			req->rq_owner->req = req;
			{
				Selection_owner sp = SEL_OWNER_PUBLIC(req->rq_owner);
				Xv_window win = xv_get(sp, XV_OWNER);
				Xv_server srv = XV_SERVER_FROM_WINDOW(win);

				xv_set(srv, SERVER_APPL_BUSY, TRUE, XV_NULL, NULL);
				xv_sel_handle_incr(req->rq_owner, srv);
				xv_set(srv, SERVER_APPL_BUSY, FALSE, XV_NULL, NULL);
			}
		}
	}
}

static int SelOwnerErrorHandler(Display *dpy, XErrorEvent *error)
{
	if (error->request_code == X_GetProperty ||
			error->request_code == X_ChangeProperty) {
		int *status;

		if (XFindContext(dpy, DefaultRootWindow(dpy), selCtx,
						(caddr_t *) & status))
			return FALSE;
		*status |= SEL_INTERNAL_ERROR;
		return TRUE;
	}
	else {
		(*OldErrorHandler) (dpy, error);
		return TRUE;
	}
}

/* we do no longer return FALSE here, the old sel svc is about to die */
Xv_private void xv_sel_handle_selection_request(XSelectionRequestEvent *reqEvent)
{
	Sel_owner_info *owner;
	Requestor *req;
	XSelectionEvent replyEvent;
	int sendEventRequired = TRUE;

	owner = xv_sel_find_selection_data(reqEvent->display, reqEvent->selection,
			reqEvent->owner);

	SetupReplyEvent(&replyEvent, reqEvent);

	if (! owner) {
		do_refuse(&replyEvent, owner);
		return;
	}

	/* Is this event for this window? */
	if (owner->xid != reqEvent->owner) {
		do_refuse(&replyEvent, owner);
		return;
	}

	/*
	 * Compare the timestamp with the period we owned the selection, if the
	 * time is outside, refuse the SelectionRequest.
	 */
	if ((owner->time >= reqEvent->time) && (reqEvent->time != CurrentTime)) {
		do_refuse(&replyEvent, owner);
		return;
	}

	/* Is this event for the selection that we register for? */
	if (owner->selection != reqEvent->selection) {
		do_refuse(&replyEvent, owner);
		return;
	}

	if (reqEvent->property == None) {
		/* An obsolete client; use the "target" atom as the property name for
		 * the reply.
		 */
		if (reqEvent->target == owner->atomList->multiple) {
			/* The MULTIPLE target atom is valid only when a property is
			 * specified.
			 */
			do_refuse(&replyEvent, owner);
			return;
		}
		else
			replyEvent.property = reqEvent->target;
	}
	owner->status = 0;

	(void)XSaveContext(reqEvent->display, DefaultRootWindow(reqEvent->display),
			selCtx, (caddr_t) & owner->status);

	owner->property = reqEvent->property;
	req = xv_alloc(Requestor);
	req->rq_requestor = reqEvent->requestor;
	req->rq_target = reqEvent->target;
	req->rq_property = reqEvent->property;
	req->rq_time = reqEvent->time;
	req->rq_multiple = FALSE;
	req->rq_timeout = xv_get(owner->public_self, SEL_TIMEOUT_VALUE);
	req->rq_incr = FALSE;
	req->rq_numIncr = 0;
	owner->req = req;
	req->rq_owner = owner;

	/*
	 * Save the client's error handler.
	 */
	if (OldErrorHandler == NULL)
		OldErrorHandler = XSetErrorHandler(SelOwnerErrorHandler);

	if (OwnerHandleReply(owner, &replyEvent, &sendEventRequired)) {
		if (replyEvent.property == None) {
			/*
			 * We have finished transferring INCR. DO not need to send
			 * PropertyNotify.
			 */
			XFree((char *)owner->req);
			owner->req = NULL;
			return;
		}
	}

	/*
	 * Send the requestor window a SelectionNotify event specifying the
	 * the end of transaction.
	 */
	if (sendEventRequired) {
		XSendEvent(owner->dpy, replyEvent.requestor, False,
					(unsigned long)NULL, (XEvent *) & replyEvent);
	}
	OwnerProcessIncr(owner);

	SelClean(owner);
}

Pkg_private int sel_wrap_convert_proc(Selection_owner owner, Atom *type,
					Xv_opaque *value, unsigned long *length, int *format)
{
	Xv_window parent = xv_get(owner, XV_OWNER);
	Xv_server srv = XV_SERVER_FROM_WINDOW(parent);
	Sel_owner_info *priv;
	int val;

	priv = SEL_OWNER_PRIVATE(owner);
	val = (*priv->convert_proc)(owner, type, value, length, format);
	if (val) {
		if (*type == xv_get(srv, SERVER_ATOM, "_SUN_DRAGDROP_DONE")) {
			xv_set(owner, SEL_DRAGDROP_DONE, NULL);
		}
		return val;
	}

	parent = xv_get(owner, XV_OWNER);
	srv = XV_SERVER_FROM_WINDOW(parent);

	/* Reference (jgvesfvchjerwvj) - see dnd_decode.c - now the
	 * Toolkit handles dnd_done.
	 */
	if (*type == xv_get(srv, SERVER_ATOM, "_SUN_DRAGDROP_DONE")) {
		/* we do the same thing as DndConvertProc im txt_move.c */
		xv_set(owner,
				SEL_DRAGDROP_DONE,
				SEL_OWN, FALSE,
				NULL);
		*format = 32;
		*length = 0;
		*value = XV_NULL;
		*type = xv_get(srv, SERVER_ATOM, "NULL");
		return TRUE;
	}

	return FALSE;
}

Xv_private void xv_sel_handle_selection_clear(XSelectionClearEvent *clrEv)
{
	Sel_owner_info *owner;

	owner = xv_sel_find_selection_data(clrEv->display, clrEv->selection,
			clrEv->window);

	if (! owner) {
		/* a case where this might happen: you perform a text dnd from
		 * a TEXTSW. As soon as the _SUN_DRAGDROP_DONE request comes,
		 * the (temporary) dnd object destroys itself.
		 */
		return;
	}

	/* Is this event for this window? */
	if (owner->xid != clrEv->window) {
		return;
	}

	/* make sure that the selection was owned before the clear event
	   was sent.  If it was owned after the clear event was sent, then
	   don't lose the selection. */
	if (owner->own && (owner->time <= clrEv->time)) {
		SelLoseOwnership(owner, TRUE);
	}
}

static int sel_owner_init(Xv_Window parent, Selection_owner sel_owner_public,
							Attr_avlist avlist, int *u)
{
	Sel_owner_info *sel_owner;
	Xv_sel_owner *sel_owner_object = (Xv_sel_owner *) sel_owner_public;

	/* Allocate and clear private data */
	sel_owner = xv_alloc(Sel_owner_info);

	/* Link private and public data */
	sel_owner_object->private_data = (Xv_opaque) sel_owner;
	sel_owner->public_self = sel_owner_public;

	/* Initialize private data */
	sel_owner->convert_proc = sel_convert_proc;
	sel_owner->dpy = (Display *) XV_DISPLAY_FROM_WINDOW( parent );
	sel_owner->xid = (XID) xv_get( parent, XV_XID );

	return XV_OK;
}

static Xv_opaque sel_owner_set_avlist(Selection_owner sel_owner_public,
										Attr_avlist avlist)
{
	Attr_avlist attrs;
	Sel_owner_info *sel_owner = SEL_OWNER_PRIVATE(sel_owner_public);
	int owner = FALSE;

	/*
	 * Parse Selection attributes before Selection_owner attributes.
	 * The call to xv_super_set_avlist is very inefficient. This call needs
	 * to be changed to a more efficient way of processing the object parent
	 * attrs before the object itself.
	 */

	/* very careful here - we had an attribute list with a few
	 * XV_KEY_DATA_REMOVE_PROC without corresponding XV_KEY_DATA -
	 * and in these cases the GENERIC set method returns something != XV_OK.
	 * I think, we don't want to know....
	 */
#ifdef BEFORE_DRA_CHANGED
	int result;

	result = xv_super_set_avlist(sel_owner_public, SELECTION_OWNER, avlist);
	if (result != XV_OK)
		return result;
#else
	xv_super_set_avlist(sel_owner_public, SELECTION_OWNER, avlist);
#endif

	for (attrs = avlist; *attrs; attrs = attr_next(attrs)) {
		switch (attrs[0]) {
			case SEL_CONVERT_PROC:
				sel_owner->convert_proc = (selection_convert_proc_t) attrs[1];

				/* Shouldn't let clients set convert_proc to NULL */
				if (sel_owner->convert_proc == NULL)
					sel_owner->convert_proc = sel_convert_proc;
				break;
			case SEL_DONE_PROC:
				sel_owner->done_proc = (selection_done_proc_t)attrs[1];
				break;
			case SEL_LOSE_PROC:
				sel_owner->lose_proc = (selection_lose_proc_t)attrs[1];
				break;
			case SEL_OWN:
				SERVERTRACE((755,"%s SEL_OWN %d -> %d\n",__FUNCTION__,
							sel_owner->own, (int)attrs[1]));
				if (sel_owner->own != (Bool) attrs[1]) {
					if (!(Bool) attrs[1])
						SelLoseOwnership(sel_owner, FALSE);
					else
						owner = TRUE;
				}
				break;
			case SEL_DRAGDROP_DONE:
				/* this is for subclasses... */
				ATTR_CONSUME(*attrs);
				break;
		}
	}
	if (owner)
		return sel_set_ownership(sel_owner);

	return XV_OK;
}

static Xv_opaque sel_owner_get_attr(Selection_owner sel_owner_public,
						int *status, Attr_attribute attr, va_list valist)
{
	Sel_owner_info *sel_owner = SEL_OWNER_PRIVATE(sel_owner_public);
	Selection_item arg;
	Sel_item_info *ip;

	switch (attr) {
		case SEL_CONVERT_PROC:
			return (Xv_opaque) sel_owner->convert_proc;
		case SEL_DONE_PROC:
			return (Xv_opaque) sel_owner->done_proc;
		case SEL_FIRST_ITEM:
			if (sel_owner->first_item)
				return (Xv_opaque) SEL_ITEM_PUBLIC(sel_owner->first_item);
			else
				return (Xv_opaque) 0;
		case SEL_LOSE_PROC:
			return (Xv_opaque) sel_owner->lose_proc;
		case SEL_NEXT_ITEM:
			arg = va_arg(valist, Selection_item);

			ip = SEL_ITEM_PRIVATE(arg);
			if (ip->next) {
				return (Xv_opaque) SEL_ITEM_PUBLIC(ip->next);
			}
			else {
				return XV_NULL;
			}
		case SEL_OWN:
			return (Xv_opaque) sel_owner->own;
		case SEL_PROP_INFO:
			SetupPropInfo(sel_owner);
			return (Xv_opaque) sel_owner->propInfo;
		default:
			*status = XV_ERROR;
			return (Xv_opaque) 0;
	}
}

static int sel_owner_destroy(Selection_owner sel_owner_public, Destroy_status status)
{
	Sel_owner_info *sel_owner = SEL_OWNER_PRIVATE(sel_owner_public);
	Selection_item si;

	if (status == DESTROY_CHECKING
			|| status == DESTROY_SAVE_YOURSELF
			|| status == DESTROY_PROCESS_DEATH)
		return XV_OK;

	while ((si = xv_get(sel_owner_public, SEL_FIRST_ITEM))) xv_destroy(si);

	if (sel_owner->own) SelLoseOwnership(sel_owner, FALSE);

    if (sel_owner->propInfo) {
    	if (sel_owner->propInfoDataAlloced && sel_owner->propInfo->data)
			xv_free(sel_owner->propInfo->data);
    	sel_owner->propInfo->data = XV_NULL;
    	xv_free(sel_owner->propInfo);
    	sel_owner->propInfo = NULL;
    }

	XDeleteContext(sel_owner->dpy, (Window) sel_owner->selection, selCtx);


/*
    if (!XFindContext( sel_owner->dpy, DefaultRootWindow(sel_owner->dpy),
					targetCtx, (caddr_t *)&list ) )
        XFree( (char *) list );
    XDeleteContext(sel_owner->dpy, DefaultRootWindow(sel_owner->dpy),targetCtx);
    targetCtx = 0;

    if (!XFindContext(sel_owner->dpy, DefaultRootWindow(sel_owner->dpy),
						propCtx, (caddr_t *)&pList ) )
        XFree( (char *) pList );

    XDeleteContext(sel_owner->dpy, DefaultRootWindow(sel_owner->dpy), propCtx );
    propCtx = 0;
*/

	/* Free up malloc'ed storage */

	RegisterSelClient(sel_owner, SEL_DELETE_CLIENT);

	if (sel_owner->req) xv_free(sel_owner->req);
	XFree((char *)sel_owner);

	return XV_OK;
}

const Xv_pkg xv_sel_owner_pkg = {
    "Selection Owner",
    ATTR_PKG_SELECTION,
    sizeof(Xv_sel_owner),
    SELECTION,
    sel_owner_init,
    sel_owner_set_avlist,
    sel_owner_get_attr,
    sel_owner_destroy,
    NULL			/* no find proc */
};
