//--------------------------------------------------------------------------------
//	ShowProcMUI - MUI graphical front end for ShowProc (vbcc only)
//
//	Copyright (C) 2025 Matthew Sawyer
//
//	This file is only built with vbcc (see Makefile). It uses the shared data
//	collection API in ShowProcCore.c, requires the MUI 3.8 SDK (MUISDK) and
//	the NList class library (NList.mcc/NListview.mcc) for the sortable list.
//--------------------------------------------------------------------------------
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <proto/dos.h>
#include <proto/exec.h>

#include <exec/ports.h>
#include <devices/timer.h>

#include <utility/tagitem.h>
#include <libraries/gadtools.h>
#include <libraries/mui.h>

// vbcc inline MUI master functions (MUI_NewObjectA, MUI_MakeObjectA, ...)
#include <inline/muimaster_protos.h>

// NList custom classes (sortable multi-column list)
#include <mui/NList_mcc.h>
#include <mui/NListview_mcc.h>

// SetAttrsA() etc. (must come after libraries/mui.h so the clib prototypes
// are not re-declared after the vbcc inline macros are defined)
#include <proto/intuition.h>

#include "ShowProc_rev.h"
#include "ShowProc.h"
#include "ShowProcCore.h"

// muimaster.library is opened automatically by vbcc's auto library
extern struct Library *MUIMasterBase;

// DoMethod() lives in amiga.lib (varargs stub for DoMethodA())
extern ULONG DoMethod(Object *obj, ULONG methodID, ...);

// BOOPSI helpers from amiga.lib, needed for the NList subclass below.
// (#undef NewObjectA: proto/intuition.h turns it into an inline macro that
// needs IntuitionBase, which this program does not open itself.)
#undef NewObjectA
extern ULONG DoSuperMethodA(struct IClass *cl, Object *obj, Msg message);
extern APTR  NewObjectA(struct IClass *classPtr, CONST_STRPTR classID, CONST struct TagItem *tagList);

//--------------------------------------------------------------------------------
// Constants
//--------------------------------------------------------------------------------
// Custom application return IDs (must not clash with MUIV_Application_ReturnID_*)
#define ID_REFRESH			1
#define ID_KILL				2
#define ID_ABOUT			3
#define ID_ABOUTMUI			4
#define ID_CLI				5
#define ID_BREAK			6

// Command line template for display mode selection (subset of ShowProc's)
#define GUI_TEMPLATE		"ALL/S,CLI=SHELL/S,SYS=SYSTEM/S"

#define OPT_GUI_ALL			0
#define OPT_GUI_CLI			1
#define OPT_GUI_SYS			2

// Menu item ID (nm_UserData value for the Kill menu item)
#define MEN_KILL			101
#define MEN_ABOUT		102
#define MEN_ABOUTMUI	103
#define MEN_QUIT		104
#define MEN_CLI_ONLY		105
#define MEN_BREAK			106

// Column indices (must match the column order in SPDisplayHook)
#define SORT_COL_NUM		0
#define SORT_COL_NAME		1
#define SORT_COL_PRI		2
#define SORT_COL_TYPE		3
#define SORT_COL_CLI		4
#define SORT_COL_STATE		5
#define SORT_COL_USED		6
#define SORT_COL_SIZE		7

//--------------------------------------------------------------------------------
// Globals
//--------------------------------------------------------------------------------
static Object		*app;		// MUI application object
static Object		*list;		// NList object (child of the listview)
static Object		*window;		// MUI window object
static Object		*ctxMenustrip;	// Context menu shown on right-click in the list


static SPTaskInfo	*tasks;		// Collected task/process entries
static int			taskCount;	// Number of entries in 'tasks'
static Mode			displayMode = MODE_SYSTEM;	// Display mode (ALL/CLI/SYS)

//--------------------------------------------------------------------------------
//	Delayed reload timer (timer.device): refreshes the list shortly after a
//	break signal so the interrupted task has time to exit.
//--------------------------------------------------------------------------------
static struct MsgPort		*breakTimerPort		= NULL;
static struct TimeRequest	*breakTimerReq		= NULL;
static BOOL					 breakTimerPending	= FALSE;

//--------------------------------------------------------------------------------
// Column display buffers (the display hook fills one set per row)
//--------------------------------------------------------------------------------
static char	colNum[16];
static char	colPri[16];
static char	colType[4];
static char	colCli[16];
static char	colUsed[16];
static char	colSize[16];

//--------------------------------------------------------------------------------
// List display hook (MUIA_NList_DisplayHook2): fills the column strings for
// one entry.  A NULL entry means NList wants the column titles.
//--------------------------------------------------------------------------------
static void __saveds SPDisplayHook(__reg("a1") struct NList_DisplayMessage* ndm, __reg("a2") Object* obj)
{
	SPTaskInfo*	entry;

	if (ndm->entry == NULL) {
		// Column titles (\33b = bold text engine code)
		ndm->strings[0] = "\33bNum";
		ndm->strings[1] = "\33bName";
		ndm->strings[2] = "\33bPri";
		ndm->strings[3] = "\33bT/P";
		ndm->strings[4] = "\33bCLI";
		ndm->strings[5] = "\33bState";
		ndm->strings[6] = "\33bStack Used";
		ndm->strings[7] = "\33bStack Size";
		return;
	}

	entry = (SPTaskInfo*)ndm->entry;

	sprintf(colNum, "%ld", entry->ti_Num);
	ndm->strings[0] = colNum;

	ndm->strings[1] = (char*)SPTaskDisplayName(entry);

	sprintf(colPri, "%ld", entry->ti_Pri);
	ndm->strings[2] = colPri;

	colType[0] = entry->ti_Type;
	colType[1] = '\0';
	ndm->strings[3] = colType;

	if (entry->ti_CliNum != 0)
		sprintf(colCli, "%ld", entry->ti_CliNum);
	else
		colCli[0] = '\0';
	ndm->strings[4] = colCli;

	ndm->strings[5] = SPGetStateName(entry->ti_State);

	sprintf(colUsed, "%ld", entry->ti_StackUsed);
	ndm->strings[6] = colUsed;

	sprintf(colSize, "%ld", entry->ti_StackSize);
	ndm->strings[7] = colSize;
}

// Hook structure for the list display hook
static struct Hook	spDisplayHook = {
	{NULL, NULL},
	(void *)SPDisplayHook,
	NULL, NULL
};

//--------------------------------------------------------------------------------
//	Case-insensitive ASCII string compare, used by the list compare hook.
//	Written locally to avoid an extra library dependency.
//--------------------------------------------------------------------------------
static int SPStricmp(const char* s1, const char* s2)
{
	int	c1, c2;

	while (*s1 != '\0' && *s2 != '\0') {
		c1 = (UBYTE)*s1;
		c2 = (UBYTE)*s2;
		if (c1 >= 'a' && c1 <= 'z')
			c1 += 'A' - 'a';
		if (c2 >= 'a' && c2 <= 'z')
			c2 += 'A' - 'a';
		if (c1 != c2)
			return c1 - c2;
		s1++;
		s2++;
	}
	return (UBYTE)*s1 - (UBYTE)*s2;
}

//--------------------------------------------------------------------------------
//	Compares two entries by one column index.  'descending' reverses the result.
//--------------------------------------------------------------------------------
static LONG SPCompareColumn(SPTaskInfo* e1, SPTaskInfo* e2, LONG col, BOOL descending)
{
	LONG	result = 0;

	switch (col)
	{
	case SORT_COL_NUM:
		result = (e1->ti_Num > e2->ti_Num) - (e1->ti_Num < e2->ti_Num);
		break;
	case SORT_COL_NAME:
		result = SPStricmp(SPTaskDisplayName(e1), SPTaskDisplayName(e2));
		break;
	case SORT_COL_PRI:
		result = (e1->ti_Pri > e2->ti_Pri) - (e1->ti_Pri < e2->ti_Pri);
		break;
	case SORT_COL_TYPE:
		result = (UBYTE)e1->ti_Type - (UBYTE)e2->ti_Type;
		break;
	case SORT_COL_CLI:
		result = (e1->ti_CliNum > e2->ti_CliNum) - (e1->ti_CliNum < e2->ti_CliNum);
		break;
	case SORT_COL_STATE:
		result = SPStricmp(SPGetStateName(e1->ti_State), SPGetStateName(e2->ti_State));
		break;
	case SORT_COL_USED:
		result = (e1->ti_StackUsed > e2->ti_StackUsed) - (e1->ti_StackUsed < e2->ti_StackUsed);
		break;
	case SORT_COL_SIZE:
		result = (e1->ti_StackSize > e2->ti_StackSize) - (e1->ti_StackSize < e2->ti_StackSize);
		break;
	}

	return descending ? -result : result;
}

//--------------------------------------------------------------------------------
//	NList compare hook (MUIA_NList_CompareHook2): orders two entries by the
//	column/direction NList passes in the compare message.  Must return
//	<0, 0 or >0 like strcmp().
//--------------------------------------------------------------------------------
static LONG __saveds SPCompareHook(__reg("a1") struct NList_CompareMessage* msg, __reg("a2") Object* obj)
{
	SPTaskInfo*	e1 = (SPTaskInfo*)msg->entry1;
	SPTaskInfo*	e2 = (SPTaskInfo*)msg->entry2;
	LONG			result;
	LONG			col1, col2;

	if (msg->sort_type == (LONG)MUIV_NList_SortType_None)
		return 0;

	col1 = msg->sort_type & MUIV_NList_TitleMark_ColMask;
	result = SPCompareColumn(e1, e2, col1,
		(msg->sort_type & MUIV_NList_TitleMark_TypeMask) != 0);

	// Secondary sort key (set by shift-clicking another column title)
	col2 = msg->sort_type2 & MUIV_NList_TitleMark2_ColMask;
	if (result != 0 || col1 == col2 || msg->sort_type2 == (LONG)MUIV_NList_SortType_None)
		return result;

	return SPCompareColumn(e1, e2, col2,
		(msg->sort_type2 & MUIV_NList_TitleMark2_TypeMask) != 0);
}

// Hook structure for the list compare hook
static struct Hook	spCompareHook = {
	{NULL, NULL},
	(void *)SPCompareHook,
	NULL, NULL
};

//--------------------------------------------------------------------------------
//	NList subclass (SPNList)
//
//	NList's built-in context menu can't be replaced by a plain
//	MUIA_ContextMenu menustrip (its superclass chain doesn't implement
//	the standard context-menu build), so we subclass NList and override
//	MUIM_NList_ContextMenuBuild to return our own menustrip instead.
//	Selections arrive via MUIA_ContextMenuTrigger as usual.
//--------------------------------------------------------------------------------
struct SPNListData {
	LONG	dummy;
};

// Context menu builder: return our task menu for any position in the list.
static ULONG SPNListContextMenuBuild(struct IClass *cl, Object *obj, struct MUIP_NList_ContextMenuBuild *msg)
{
	if (ctxMenustrip == NULL)
		return (ULONG)-1;	// tell NList: no menu at all
	return (ULONG)ctxMenustrip;
}

// Class dispatcher: only MUIM_NList_ContextMenuBuild is handled here,
// everything else goes to the NList superclass.
static ULONG __saveds SPNListDispatcher(__reg("a0") struct IClass *cl, __reg("a2") Object *obj, __reg("a1") Msg msg)
{
	switch (msg->MethodID)
	{
		case MUIM_NList_ContextMenuBuild:
			return SPNListContextMenuBuild(cl, obj, (APTR)msg);
	}
	return DoSuperMethodA(cl, obj, msg);
}

//--------------------------------------------------------------------------------
//	Parse command line for display mode (ALL/S, CLI=SHELL/S, SYS=SYSTEM/S).
//	Defaults to MODE_SYSTEM.  Only meaningful when launched from a CLI.
//--------------------------------------------------------------------------------
static Mode ParseArgs(void)
{
	struct RDArgs*	rdargs;
	long			opts[3] = {0};
	Mode			mode = MODE_SYSTEM;
	rdargs = ReadArgs(GUI_TEMPLATE, opts, NULL);
	if (rdargs == NULL)
		return mode;

	if (opts[OPT_GUI_CLI])
		mode = MODE_CLI;
	else if (opts[OPT_GUI_ALL])
		mode = MODE_ALL;
	else if (opts[OPT_GUI_SYS])
		mode = MODE_SYSTEM;

	FreeArgs(rdargs);
	return mode;
}

//--------------------------------------------------------------------------------
//	Collects the task/process info into a freshly allocated array.
//	Returns the entry count, or -1 on error (already reported).  The caller
//	owns the returned array and must free() it.
//--------------------------------------------------------------------------------
static int CollectTasks(SPTaskInfo** outTasks)
{
	SPTaskInfo*	newTasks;
	int			maxEntries, count;

	if (displayMode == MODE_CLI)
	{
		// Shell/CLI processes only (CLI=SHELL): collect by CLI number
		int maxCli	= MaxCli();
		int finish	= maxCli > 1000 ? 999 : maxCli - 1;

		maxEntries = finish > 0 ? finish : 1;

		newTasks = (SPTaskInfo*)malloc(maxEntries * sizeof(SPTaskInfo));
		if (newTasks == NULL) {
			Printf("%s\n", STR_ERR_NOMEM);
			return -1;
		}

		count = SPCollectCli(newTasks, maxEntries, 1, finish, NULL);
	}
	else
	{
		maxEntries = SPCountSystemTasks();
		if (maxEntries < 1)
			maxEntries = 1;

		newTasks = (SPTaskInfo*)malloc(maxEntries * sizeof(SPTaskInfo));
		if (newTasks == NULL) {
			Printf("%s\n", STR_ERR_NOMEM);
			return -1;
		}

		count = SPCollectSystem(newTasks, maxEntries, NULL);
	}

	if (count < 0) {
		free(newTasks);
		Printf("%s\n", STR_ERR_GET_OWN_PROC);
		return -1;
	}

	*outTasks = newTasks;
	return count;
}

//--------------------------------------------------------------------------------
//	Collects the task/process info and reloads the list.
//--------------------------------------------------------------------------------
static void LoadTasks(void)
{
	SPTaskInfo*	newTasks = NULL;
	APTR*		entryPtrs = NULL;
	int			count, i;

	count = CollectTasks(&newTasks);
	if (count < 0)
		return;

	if (count == 0)
	{
		free(newTasks);
		newTasks = NULL;
	}
	else
	{
		entryPtrs = (APTR*)malloc(count * sizeof(APTR));
		if (entryPtrs == NULL) {
			Printf("%s\n", STR_ERR_NOMEM);
			free(newTasks);
			return;
		}

		for (i = 0; i < count; i++)
			entryPtrs[i] = &newTasks[i];
	}

	// Replace the list contents
	DoMethod(list, MUIM_NList_Clear);

	free(tasks);
	tasks = newTasks;
	taskCount = count;

	if (count > 0)
	{
		DoMethod(list, MUIM_NList_Insert, entryPtrs, count, MUIV_NList_Insert_Bottom, 0);
		free(entryPtrs);

		// Re-apply the current sort after a reload (NList keeps the
		// sort column/direction in its attributes, the hook reads them)
		{
			ULONG	sortType = MUIV_NList_SortType_None;

			GetAttr(MUIA_NList_SortType, list, &sortType);
			if (sortType != (ULONG)MUIV_NList_SortType_None)
				DoMethod(list, MUIM_NList_Sort);
		}
	}
}

static BOOL	KillTask(SPTaskInfo* ti);
static void	SendBreakActiveTask(void);

//--------------------------------------------------------------------------------
//	Kill the task/process shown in the currently active list entry.
//	AmigaOS has no safe cross-task kill; RemTask() is the only removal
//	mechanism and can destabilize the system if misused.  A confirmation
//	dialog and a live-list revalidation are done as a safety measure.
//--------------------------------------------------------------------------------
//	Inform the user that no task/process is currently selected.
//--------------------------------------------------------------------------------
static void SPNoSelectionInfo(void)
{
	MUI_RequestA(app, window, 0, "ShowProc", "_OK",
		"No task or process selected.", NULL);
}

static void KillActiveTask(void)
{
	APTR			entryPtr = NULL;
	SPTaskInfo*		ti;
	ULONG			reqParams[1];

	// Get the active (selected) list entry
	DoMethod(list, MUIM_NList_GetEntry, MUIV_NList_GetEntry_Active, &entryPtr);
	if (entryPtr == NULL)
	{
		SPNoSelectionInfo();
		return;
	}

	ti = (SPTaskInfo*)entryPtr;
	if (ti->ti_Task == NULL)
		return;

	// Ask for confirmation (MUI_Request returns 1 for the first/left gadget)
	reqParams[0] = (ULONG)SPTaskDisplayName(ti);
	if (MUI_RequestA(app, window, 0, "ShowProc", "_Kill|_Cancel",
			"Kill \"%s\"?", reqParams) != 1)
		return;

	if (KillTask(ti))
		LoadTasks();
}

//--------------------------------------------------------------------------------
//	Removes a task from the system task lists.
//	Returns TRUE if the task was found (and removed), FALSE otherwise.
//--------------------------------------------------------------------------------
static BOOL KillTask(SPTaskInfo* ti)
{
	struct Task*	task = (struct Task*)ti->ti_Task;
	struct List*	taskList;
	struct Node*	node;
	int				i;
	BOOL			found = FALSE;

	if (task == NULL)
		return FALSE;

	// Never kill ourselves
	if (task == (struct Task*)FindTask(NULL))
		return FALSE;

	Forbid();
	for (i = 0; i < 2 && !found; i++)
	{
		taskList = (i == 0) ? &SysBase->TaskReady : &SysBase->TaskWait;
		for (node = taskList->lh_Head; node->ln_Succ != NULL; node = node->ln_Succ)
		{
			if (node == (struct Node*)task)
			{
				found = TRUE;
				break;
			}
		}
	}

	if (found)
		RemTask(task);

	Permit();

	return found;
}

//--------------------------------------------------------------------------------
//	Send a Ctrl-C break (SIGBREAKF_CTRL_C) to the task/process shown in the
//	currently active list entry.  Unlike Kill, this lets the task run its
//	own shutdown path (the same signal a shell sends on Ctrl-C).
//--------------------------------------------------------------------------------
static void SendBreakActiveTask(void)
{
	APTR			entryPtr = NULL;
	SPTaskInfo*		ti;
	struct Task*	task;
	struct List*	taskList;
	struct Node*	node;
	int				i;
	BOOL			found = FALSE;

	// Get the active (selected) list entry
	DoMethod(list, MUIM_NList_GetEntry, MUIV_NList_GetEntry_Active, &entryPtr);
	if (entryPtr == NULL)
	{
		SPNoSelectionInfo();
		return;
	}

	ti = (SPTaskInfo*)entryPtr;
	if (ti->ti_Task == NULL)
		return;

	task = (struct Task*)ti->ti_Task;

	// Never signal ourselves
	if (task == (struct Task*)FindTask(NULL))
		return;

	Forbid();
	for (i = 0; i < 2 && !found; i++)
	{
		taskList = (i == 0) ? &SysBase->TaskReady : &SysBase->TaskWait;
		for (node = taskList->lh_Head; node->ln_Succ != NULL; node = node->ln_Succ)
		{
			if (node == (struct Node*)task)
			{
				found = TRUE;
				break;
			}
		}
	}

	if (found)
		Signal(task, SIGBREAKF_CTRL_C);

	Permit();
}

//--------------------------------------------------------------------------------
//	Timer helpers for the delayed reload after a break.
//--------------------------------------------------------------------------------
static ULONG BreakTimerMask(void)
{
	return (breakTimerPort != NULL) ? (1UL << breakTimerPort->mp_SigBit) : 0;
}

static BOOL StartBreakTimer(void)
{
	if (breakTimerReq == NULL || breakTimerPending)
		return FALSE;

	breakTimerReq->tr_node.io_Command = TR_ADDREQUEST;
	breakTimerReq->tr_time.tv_secs	= 2;
	breakTimerReq->tr_time.tv_micro	= 0;	// timer.device requires tv_micro < 1000000

	SendIO((struct IORequest *)breakTimerReq);
	breakTimerPending = TRUE;
	return TRUE;
}

static void InitBreakTimer(void)
{
	breakTimerPort = CreateMsgPort();
	if (breakTimerPort == NULL)
		return;

	breakTimerReq = (struct TimeRequest *)CreateIORequest(breakTimerPort, sizeof(struct TimeRequest));
	if (breakTimerReq == NULL) {
		DeleteMsgPort(breakTimerPort);
		breakTimerPort = NULL;
		return;
	}

	if (OpenDevice(TIMERNAME, UNIT_MICROHZ, (struct IORequest *)breakTimerReq, 0) != 0) {
		DeleteIORequest(breakTimerReq);
		breakTimerReq = NULL;
		DeleteMsgPort(breakTimerPort);
		breakTimerPort = NULL;
	}
}

static void StopBreakTimer(void)
{
	if (breakTimerReq != NULL) {
		if (breakTimerPending) {
			AbortIO((struct IORequest *)breakTimerReq);
			WaitIO((struct IORequest *)breakTimerReq);
			breakTimerPending = FALSE;
		}
		CloseDevice((struct IORequest *)breakTimerReq);
		DeleteIORequest(breakTimerReq);
		breakTimerReq = NULL;
	}
	if (breakTimerPort != NULL) {
		DeleteMsgPort(breakTimerPort);
		breakTimerPort = NULL;
	}
}

//--------------------------------------------------------------------------------
//	main()
//--------------------------------------------------------------------------------
// Menu definitions: ShowProc (About/About MUI/Quit) + Task (Kill/Send Break)
static struct NewMenu menuData[] = {
	{ NM_TITLE, "ShowProc", NULL, 0, 0, 0 },
	{ NM_ITEM,  "About",    NULL, 0, 0, (APTR)MEN_ABOUT },
	{ NM_ITEM,  "About MUI",NULL, 0, 0, (APTR)MEN_ABOUTMUI },
	{ NM_ITEM,  "CLI Only", NULL, CHECKIT, 0, (APTR)MEN_CLI_ONLY },
	{ NM_ITEM,  "Quit",     NULL, 0, 0, (APTR)MEN_QUIT },
	{ NM_TITLE, "Task",     NULL, 0, 0, 0 },
	{ NM_ITEM,  "Send Break", NULL, 0, 0, (APTR)MEN_BREAK },
	{ NM_ITEM,  "Kill",     NULL, 0, 0, (APTR)MEN_KILL },
	{ NM_END,   NULL,       NULL, 0, 0, 0 }
};

// Context menu shown on right-click in the task list (replaces NList's
// built-in column menu).  Mirrors the Task menu.  The NM_TITLE is required:
// MUIO_MenustripNM only attaches items to a Menu created by an NM_TITLE,
// so without one the menustrip ends up empty.
static struct NewMenu ctxMenuData[] = {
	{ NM_TITLE, "Task",       NULL, 0, 0, 0 },
	{ NM_ITEM,  "Send Break", NULL, 0, 0, (APTR)MEN_BREAK },
	{ NM_ITEM,  "Kill",       NULL, 0, 0, (APTR)MEN_KILL },
	{ NM_END,   NULL,         NULL, 0, 0, 0 }
};

//--------------------------------------------------------------------------------
//	Shows the About dialog (project info, copyright & contributions).
//--------------------------------------------------------------------------------
static void ShowAbout(void)
{
	static char aboutFormat[] =
		"ShowProc\n"
		"Process & task monitor for AmigaOS\n"
		"\n"
		"Project: https://github.com/deeveon/ShowProc\n"
		"\n"
		"Copyright (C) 2025 Matthew Sawyer\n"
		"\n"
		"Contributions: Jeremy Bauer";

	MUI_RequestA(app, window, 0, "About ShowProc", "OK", aboutFormat, NULL);
}

int main(void)
{
	Object			*listview, *refreshBtn, *quitBtn, *buttonGroup, *mainGroup, *menustrip;
	Object			*ctxKillItem, *ctxBreakItem;
	struct MUI_CustomClass	*nlistClass;
	SPTaskInfo*	initialTasks = NULL;
	APTR*		initialEntries = NULL;
	int			initialCount, i;
	ULONG			refreshParams[2];
	ULONG			quitParams[2];
	struct TagItem	listTags[10];
	struct TagItem	listviewTags[2];
	struct TagItem	buttonGroupTags[5];
	struct TagItem	mainGroupTags[3];
	struct TagItem	windowTags[6];
	struct TagItem	appTags[3];
	struct TagItem	openTags[2];
	struct TagItem	closeTags[2];
	ULONG			sigs = 0;
	LONG			ret;

	// Check minimum Kickstart & AmigaOS version requirements
	if (SPCheckRequirements() == FALSE)
		return RETURN_FAIL;

	// Set the program name for our own process
	SetProgramName(PROGRAM);

	// Parse command line for display mode (ALL/S, CLI=SHELL/S, SYS=SYSTEM/S)
	displayMode = ParseArgs();

	// Check the MUI version (muimaster.library V11 = MUI 3.8)
	if (MUIMasterBase == NULL || MUIMasterBase->lib_Version < MUIMASTER_VMIN) {
		Printf("ShowProcMUI requires MUI 3.8 or higher\n");
		return RETURN_FAIL;
	}

	// Collect the initial task/process data before creating the list.
	// The entries are passed to NList via MUIA_NList_SourceArray so that
	// MUIA_NList_AdjustWidth can size the list to its widest entry.
	tasks = NULL;
	taskCount = 0;
	initialCount = CollectTasks(&initialTasks);
	if (initialCount < 0)
		return RETURN_FAIL;

	if (initialCount == 0)
	{
		free(initialTasks);
		initialTasks = NULL;
	}
	else
	{
		// MUIA_NList_SourceArray is read until a NULL terminator
		// (NL_List_Insert count -1), so allocate one extra slot.
		initialEntries = (APTR*)malloc((initialCount + 1) * sizeof(APTR));
		if (initialEntries == NULL) {
			Printf("%s\n", STR_ERR_NOMEM);
			free(initialTasks);
			return RETURN_FAIL;
		}
		for (i = 0; i < initialCount; i++)
			initialEntries[i] = &initialTasks[i];
		initialEntries[initialCount] = NULL;
	}

	tasks = initialTasks;
	taskCount = initialCount;

	// Context menu for right-clicks in the list (task actions,
	// mirrors the Task menu).  Served by the SPNList subclass below.
	{
		ULONG	ctxParams[3] = { (ULONG)ctxMenuData, 0, 0 };

		ctxMenustrip = MUI_MakeObjectA(MUIO_MenustripNM, ctxParams);
		if (ctxMenustrip == NULL) {
			Printf("Failed to create context menu object\n");
			return RETURN_FAIL;
		}

		ctxKillItem  = (Object*)DoMethod(ctxMenustrip, MUIM_FindUData, MEN_KILL);
		ctxBreakItem = (Object*)DoMethod(ctxMenustrip, MUIM_FindUData, MEN_BREAK);
	}

	// Custom NList subclass providing our context menu.
	nlistClass = MUI_CreateCustomClass(NULL, (char*)MUIC_NList, NULL,
		sizeof(struct SPNListData), (APTR)SPNListDispatcher);
	if (nlistClass == NULL) {
		Printf("Failed to create NList subclass\n");
		return RETURN_FAIL;
	}

	// NList object: multi-column format, titles, display & compare hooks.
	// NList provides sortable column titles (click to sort, again to
	// reverse); all columns are sortable (MinColSortable 0).
	// W=-1 sizes each column to its widest entry so nothing is clipped;
	// AdjustWidth makes the whole list exactly as wide as its contents.
	// The Name column is capped at ~40 chars (longer names can be shown
	// by widening the column manually).
	listTags[0].ti_Tag		= MUIA_NList_Format;
	listTags[0].ti_Data		= (ULONG)"BAR W=-1,BAR W=-1,MACW=40,BAR W=-1,BAR W=-1,BAR W=-1,BAR W=-1,BAR W=-1,W=-1";
	listTags[1].ti_Tag		= MUIA_NList_Title;
	listTags[1].ti_Data		= TRUE;
	listTags[2].ti_Tag		= MUIA_NList_DisplayHook2;
	listTags[2].ti_Data		= (ULONG)&spDisplayHook;
	listTags[3].ti_Tag		= MUIA_NList_CompareHook2;
	listTags[3].ti_Data		= (ULONG)&spCompareHook;
	listTags[4].ti_Tag		= MUIA_NList_MinColSortable;
	listTags[4].ti_Data		= 0;
	listTags[5].ti_Tag		= MUIA_NList_TitleSeparator;
	listTags[5].ti_Data		= TRUE;
	listTags[6].ti_Tag		= MUIA_NList_SourceArray;
	listTags[6].ti_Data		= (ULONG)initialEntries;
	listTags[7].ti_Tag		= MUIA_NList_AdjustWidth;
	listTags[7].ti_Data		= TRUE;
	// Ask NList for its context menu mechanism; the SPNList subclass
	// intercepts the build and returns our task menu instead.
	listTags[8].ti_Tag		= MUIA_ContextMenu;
	listTags[8].ti_Data		= MUIV_NList_ContextMenu_Always;
	listTags[9].ti_Tag		= TAG_DONE;
	listTags[9].ti_Data		= 0;

	list = (Object*)NewObjectA(nlistClass->mcc_Class, NULL, listTags);
	if (list == NULL) {
		Printf("Failed to create list object (is NList.mcc installed?)\n");
		MUI_DeleteCustomClass(nlistClass);
		return RETURN_FAIL;
	}

	// SourceArray was only needed at init; the entries themselves live
	// in the 'tasks' array.
	free(initialEntries);

	// NListview object wraps the NList (provides scrollbars)
	listviewTags[0].ti_Tag	= MUIA_NListview_NList;
	listviewTags[0].ti_Data	= (ULONG)list;
	listviewTags[1].ti_Tag	= TAG_DONE;
	listviewTags[1].ti_Data	= 0;

	listview = MUI_NewObjectA(MUIC_NListview, listviewTags);
	if (listview == NULL) {
		Printf("Failed to create listview object\n");
		MUI_DisposeObject(app);
		return RETURN_FAIL;
	}

	// Buttons (builtin object collection)
	refreshParams[0] = (ULONG)"_Refresh";
	refreshParams[1] = 0;
	quitParams[0]	= (ULONG)"_Quit";
	quitParams[1]	= 0;

	refreshBtn = MUI_MakeObjectA(MUIO_Button, refreshParams);
	quitBtn		= MUI_MakeObjectA(MUIO_Button, quitParams);
	if (refreshBtn == NULL || quitBtn == NULL) {
		Printf("Failed to create button objects\n");
		MUI_DisposeObject(app);
		return RETURN_FAIL;
	}

	// Button group (horizontal, same size)
	buttonGroupTags[0].ti_Tag	= MUIA_Group_Horiz;
	buttonGroupTags[0].ti_Data	= TRUE;
	buttonGroupTags[1].ti_Tag	= MUIA_Group_SameSize;
	buttonGroupTags[1].ti_Data	= TRUE;
	buttonGroupTags[2].ti_Tag	= MUIA_Group_Child;
	buttonGroupTags[2].ti_Data	= (ULONG)refreshBtn;
	buttonGroupTags[3].ti_Tag	= MUIA_Group_Child;
	buttonGroupTags[3].ti_Data	= (ULONG)quitBtn;
	buttonGroupTags[4].ti_Tag	= TAG_DONE;
	buttonGroupTags[4].ti_Data	= 0;

	buttonGroup = MUI_NewObjectA(MUIC_Group, buttonGroupTags);
	if (buttonGroup == NULL) {
		Printf("Failed to create button group\n");
		MUI_DisposeObject(app);
		return RETURN_FAIL;
	}

	// Main group (vertical): listview on top, buttons below
	mainGroupTags[0].ti_Tag	= MUIA_Group_Child;
	mainGroupTags[0].ti_Data	= (ULONG)listview;
	mainGroupTags[1].ti_Tag	= MUIA_Group_Child;
	mainGroupTags[1].ti_Data	= (ULONG)buttonGroup;
	mainGroupTags[2].ti_Tag	= TAG_DONE;
	mainGroupTags[2].ti_Data	= 0;

	mainGroup = MUI_NewObjectA(MUIC_Group, mainGroupTags);
	if (mainGroup == NULL) {
		Printf("Failed to create main group\n");
		MUI_DisposeObject(app);
		return RETURN_FAIL;
	}

	// Window
	// Menu strip: ShowProc (About/About MUI/Quit) + Task (Kill), from a NewMenu array
	{
		ULONG	stripParams[3] = { (ULONG)menuData, 0, 0 };

		menustrip = MUI_MakeObjectA(MUIO_MenustripNM, stripParams);
		if (menustrip == NULL) {
			Printf("Failed to create menustrip object\n");
			return RETURN_FAIL;
		}
	}

	windowTags[0].ti_Tag		= MUIA_Window_Title;
	windowTags[0].ti_Data		= (ULONG)"ShowProc";
	windowTags[1].ti_Tag		= MUIA_Window_Menustrip;
	windowTags[1].ti_Data		= (ULONG)menustrip;
	windowTags[2].ti_Tag		= MUIA_Window_RootObject;
	windowTags[2].ti_Data		= (ULONG)mainGroup;
	// Window width is automatic: the list's AdjustWidth reports the
	// content width, so the window opens exactly wide enough.  Height
	// shows up to ~13 rows plus the buttons (fewer rows when there are
	// fewer entries, e.g. in CLI=SHELL mode).
	{
		ULONG	lineHeight = 13;
		LONG	rows = taskCount < 13 ? taskCount : 13;
		LONG	winHeight;

		GetAttr(MUIA_NList_LineHeight, list, &lineHeight);
		if (lineHeight < 8 || lineHeight > 40)
			lineHeight = 13;

		winHeight = 70 + rows * (LONG)lineHeight;
		if (winHeight < 110)
			winHeight = 110;
		if (winHeight > 460)
			winHeight = 460;

		windowTags[3].ti_Tag		= MUIA_Window_Width;
		windowTags[3].ti_Data		= MUIV_Window_Width_Default;
		windowTags[4].ti_Tag		= MUIA_Window_Height;
		windowTags[4].ti_Data		= winHeight;
	}
	windowTags[5].ti_Tag		= TAG_DONE;
	windowTags[5].ti_Data		= 0;

	window = MUI_NewObjectA(MUIC_Window, windowTags);
	if (window == NULL) {
		Printf("Failed to create window object\n");
		MUI_DisposeObject(app);
		return RETURN_FAIL;
	}

	// Application
	appTags[0].ti_Tag			= MUIA_Application_Title;
	appTags[0].ti_Data			= (ULONG)"ShowProc";
	appTags[1].ti_Tag			= MUIA_Application_Window;
	appTags[1].ti_Data			= (ULONG)window;
	appTags[2].ti_Tag			= TAG_DONE;
	appTags[2].ti_Data			= 0;

	app = MUI_NewObjectA(MUIC_Application, appTags);
	if (app == NULL) {
		Printf("Failed to create application object\n");
		MUI_DisposeObject(window);
		return RETURN_FAIL;
	}

	// Notifications: window close & Quit button exit, Refresh button reloads
	DoMethod(window, MUIM_Notify, MUIA_Window_CloseRequest, TRUE,
		app, 2, MUIM_Application_ReturnID, MUIV_Application_ReturnID_Quit);
	DoMethod(refreshBtn, MUIM_Notify, MUIA_Pressed, FALSE,
		app, 2, MUIM_Application_ReturnID, ID_REFRESH);
	DoMethod(quitBtn, MUIM_Notify, MUIA_Pressed, FALSE,
		app, 2, MUIM_Application_ReturnID, MUIV_Application_ReturnID_Quit);

	// Menu actions: ShowProc->About/About MUI/Quit, Task->Kill
	DoMethod(app, MUIM_Notify, MUIA_Application_MenuAction, MEN_ABOUT,
		app, 2, MUIM_Application_ReturnID, ID_ABOUT);
	DoMethod(app, MUIM_Notify, MUIA_Application_MenuAction, MEN_ABOUTMUI,
		app, 2, MUIM_Application_ReturnID, ID_ABOUTMUI);
	DoMethod(app, MUIM_Notify, MUIA_Application_MenuAction, MEN_QUIT,
		app, 2, MUIM_Application_ReturnID, MUIV_Application_ReturnID_Quit);
	DoMethod(app, MUIM_Notify, MUIA_Application_MenuAction, MEN_KILL,
		app, 2, MUIM_Application_ReturnID, ID_KILL);
	DoMethod(app, MUIM_Notify, MUIA_Application_MenuAction, MEN_CLI_ONLY,
		app, 2, MUIM_Application_ReturnID, ID_CLI);
	DoMethod(app, MUIM_Notify, MUIA_Application_MenuAction, MEN_BREAK,
		app, 2, MUIM_Application_ReturnID, ID_BREAK);

	// Sortable column titles: a click sorts by that column, a second
	// click reverses direction; shift-click sets a secondary sort key.
	// The SortType notifies keep the sort arrow in the column title.
	DoMethod(list, MUIM_Notify, MUIA_NList_TitleClick, MUIV_EveryTime,
		list, 4, MUIM_NList_Sort3, MUIV_TriggerValue,
		MUIV_NList_SortTypeAdd_2Values, MUIV_NList_Sort3_SortType_Both);
	DoMethod(list, MUIM_Notify, MUIA_NList_TitleClick2, MUIV_EveryTime,
		list, 4, MUIM_NList_Sort3, MUIV_TriggerValue,
		MUIV_NList_SortTypeAdd_2Values, MUIV_NList_Sort3_SortType_2);
	DoMethod(list, MUIM_Notify, MUIA_NList_SortType, MUIV_EveryTime,
		list, 3, MUIM_Set, MUIA_NList_TitleMark, MUIV_TriggerValue);
	DoMethod(list, MUIM_Notify, MUIA_NList_SortType2, MUIV_EveryTime,
		list, 3, MUIM_Set, MUIA_NList_TitleMark2, MUIV_TriggerValue);

	// Context menu (right-click on the list): the trigger value is the
	// selected menuitem object, returned as the application id.
	DoMethod(list, MUIM_Notify, MUIA_ContextMenuTrigger, MUIV_EveryTime,
		app, 2, MUIM_Application_ReturnID, MUIV_TriggerValue);

	// The list is already populated via MUIA_NList_SourceArray.

	// Open the window
	openTags[0].ti_Tag	= MUIA_Window_Open;
	openTags[0].ti_Data	= TRUE;
	openTags[1].ti_Tag	= TAG_DONE;
	openTags[1].ti_Data	= 0;
	SetAttrsA(window, openTags);

	// Reflect a CLI=SHELL launch in the menu checkmark
	if (displayMode == MODE_CLI)
	{
		Object *item = (Object*)DoMethod(menustrip, MUIM_FindUData, MEN_CLI_ONLY);
		if (item)
			DoMethod(item, MUIM_Set, MUIA_Menuitem_Checked, TRUE);
	}

	InitBreakTimer();

	// Input loop
	while ((ret = (LONG)DoMethod(app, MUIM_Application_NewInput, &sigs)) != MUIV_Application_ReturnID_Quit)
	{
		// Context menu picks arrive as the menuitem object pointer;
		// map them to the same ids the Task menu uses.
		if (ctxKillItem != NULL && ret == (LONG)ctxKillItem)
			ret = ID_KILL;
		else if (ctxBreakItem != NULL && ret == (LONG)ctxBreakItem)
			ret = ID_BREAK;

		if (ret == ID_REFRESH)
			LoadTasks();

		if (ret == ID_KILL)
			KillActiveTask();

		if (ret == ID_BREAK)
		{
			SendBreakActiveTask();
			if (!StartBreakTimer())
				LoadTasks();
		}

		if (ret == ID_ABOUT)
			ShowAbout();

		if (ret == ID_ABOUTMUI)
			DoMethod(app, MUIM_Application_AboutMUI, window);

		if (ret == ID_CLI)
		{
			displayMode = (displayMode == MODE_CLI) ? MODE_SYSTEM : MODE_CLI;
			{
				Object *item = (Object*)DoMethod(menustrip, MUIM_FindUData, MEN_CLI_ONLY);
				if (item)
					DoMethod(item, MUIM_Set, MUIA_Menuitem_Checked, (displayMode == MODE_CLI) ? TRUE : FALSE);
			}
			LoadTasks();
		}

		if (sigs)
		{
			sigs = Wait(sigs | SIGBREAKF_CTRL_C | BreakTimerMask());
			if (sigs & SIGBREAKF_CTRL_C)
				break;
			if (sigs & BreakTimerMask())
			{
				WaitIO((struct IORequest *)breakTimerReq);
				breakTimerPending = FALSE;
				LoadTasks();
			}
		}
	}

	StopBreakTimer();

	// Close the window
	closeTags[0].ti_Tag	= MUIA_Window_Open;
	closeTags[0].ti_Data	= FALSE;
	closeTags[1].ti_Tag	= TAG_DONE;
	closeTags[1].ti_Data	= 0;
	SetAttrsA(window, closeTags);

	// Shut down
	MUI_DisposeObject(app);		/* dispose all objects */
	MUI_DeleteCustomClass(nlistClass);
	free(tasks);

	return RETURN_OK;
}
