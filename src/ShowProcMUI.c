//--------------------------------------------------------------------------------
//	ShowProcMUI - MUI graphical front end for ShowProc (vbcc only)
//
//	Copyright (C) 2025 Matthew Sawyer
//
//	This file is only built with vbcc (see Makefile). It uses the shared data
//	collection API in ShowProcCore.c and requires the MUI 3.8 SDK (MUISDK).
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

//--------------------------------------------------------------------------------
// Globals
//--------------------------------------------------------------------------------
static Object		*app;		// MUI application object
static Object		*list;		// MUI list object (child of the listview)
static Object		*window;		// MUI window object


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
// List display hook: fills the column strings for one entry.
// A NULL entry means MUI wants the column titles.
//--------------------------------------------------------------------------------
static ULONG __saveds SPDisplayHook(__reg("a1") SPTaskInfo* entry, __reg("a2") char** columns)
{
	if (entry == NULL) {
		// Column titles (\33b = bold text engine code)
		columns[0] = "\33bNum";
		columns[1] = "\33bName";
		columns[2] = "\33bPri";
		columns[3] = "\33bT/P";
		columns[4] = "\33bCLI";
		columns[5] = "\33bState";
		columns[6] = "\33bStack Used";
		columns[7] = "\33bStack Size";
		return 0;
	}

	sprintf(colNum, "%ld", entry->ti_Num);
	columns[0] = colNum;

	columns[1] = (char*)SPTaskDisplayName(entry);

	sprintf(colPri, "%ld", entry->ti_Pri);
	columns[2] = colPri;

	colType[0] = entry->ti_Type;
	colType[1] = '\0';
	columns[3] = colType;

	if (entry->ti_CliNum != 0)
		sprintf(colCli, "%ld", entry->ti_CliNum);
	else
		colCli[0] = '\0';
	columns[4] = colCli;

	columns[5] = SPGetStateName(entry->ti_State);

	sprintf(colUsed, "%ld", entry->ti_StackUsed);
	columns[6] = colUsed;

	sprintf(colSize, "%ld", entry->ti_StackSize);
	columns[7] = colSize;

	return 0;
}

// Hook structure for the list display hook
static struct Hook	spDisplayHook = {
	{NULL, NULL},
	(void *)SPDisplayHook,
	NULL, NULL
};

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
//	Collects the task/process info and reloads the list.
//--------------------------------------------------------------------------------
static void LoadTasks(void)
{
	SPTaskInfo*	newTasks;
	APTR*		entryPtrs;
	int			maxEntries, count, i;

	if (displayMode == MODE_CLI)
	{
		// Shell/CLI processes only (CLI=SHELL): collect by CLI number
		int maxCli	= MaxCli();
		int finish	= maxCli > 1000 ? 999 : maxCli - 1;

		maxEntries = finish > 0 ? finish : 1;

		newTasks = (SPTaskInfo*)malloc(maxEntries * sizeof(SPTaskInfo));
		if (newTasks == NULL) {
			Printf("%s\n", STR_ERR_NOMEM);
			return;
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
			return;
		}

		count = SPCollectSystem(newTasks, maxEntries, NULL);
	}

	if (count < 0) {
		free(newTasks);
		Printf("%s\n", STR_ERR_GET_OWN_PROC);
		return;
	}

	if (count == 0)
	{
		free(newTasks);
		DoMethod(list, MUIM_List_Clear);
		free(tasks);
		tasks = NULL;
		taskCount = 0;
		return;
	}

	entryPtrs = (APTR*)malloc(count * sizeof(APTR));
	if (entryPtrs == NULL) {
		free(newTasks);
		Printf("%s\n", STR_ERR_NOMEM);
		return;
	}

	for (i = 0; i < count; i++)
		entryPtrs[i] = &newTasks[i];

	// Replace the list contents
	DoMethod(list, MUIM_List_Clear);

	free(tasks);
	tasks = newTasks;
	taskCount = count;

	if (count > 0)
		DoMethod(list, MUIM_List_Insert, entryPtrs, count, MUIV_List_Insert_Bottom);

	free(entryPtrs);
}

static BOOL	KillTask(SPTaskInfo* ti);
static void	SendBreakActiveTask(void);

//--------------------------------------------------------------------------------
//	Kill the task/process shown in the currently active list entry.
//	AmigaOS has no safe cross-task kill; RemTask() is the only removal
//	mechanism and can destabilize the system if misused.  A confirmation
//	dialog and a live-list revalidation are done as a safety measure.
//--------------------------------------------------------------------------------
static void KillActiveTask(void)
{
	APTR			entryPtr = NULL;
	SPTaskInfo*		ti;
	ULONG			reqParams[1];

	// Get the active (selected) list entry
	DoMethod(list, MUIM_List_GetEntry, MUIV_List_GetEntry_Active, &entryPtr);
	if (entryPtr == NULL)
		return;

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
	DoMethod(list, MUIM_List_GetEntry, MUIV_List_GetEntry_Active, &entryPtr);
	if (entryPtr == NULL)
		return;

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
	{ NM_ITEM,  "Kill",     NULL, 0, 0, (APTR)MEN_KILL },
	{ NM_ITEM,  "Send Break", NULL, 0, 0, (APTR)MEN_BREAK },
	{ NM_END,   NULL,       NULL, 0, 0, 0 }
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
	ULONG			refreshParams[2];
	ULONG			quitParams[2];
	struct TagItem	listTags[4];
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

	// List object: multi-column format, titles & display hook
	listTags[0].ti_Tag		= MUIA_List_Format;
	listTags[0].ti_Data		= (ULONG)"BAR W=5,BAR W=200,BAR W=5,BAR W=5,BAR W=5,BAR W=8,BAR W=12,W=12";
	listTags[1].ti_Tag		= MUIA_List_Title;
	listTags[1].ti_Data		= TRUE;
	listTags[2].ti_Tag		= MUIA_List_DisplayHook;
	listTags[2].ti_Data		= (ULONG)&spDisplayHook;
	listTags[3].ti_Tag		= TAG_DONE;
	listTags[3].ti_Data		= 0;

	list = MUI_NewObjectA(MUIC_List, listTags);
	if (list == NULL) {
		Printf("Failed to create list object\n");
		return RETURN_FAIL;
	}

	// Listview object wraps the list
	listviewTags[0].ti_Tag	= MUIA_Listview_List;
	listviewTags[0].ti_Data	= (ULONG)list;
	listviewTags[1].ti_Tag	= TAG_DONE;
	listviewTags[1].ti_Data	= 0;

	listview = MUI_NewObjectA(MUIC_Listview, listviewTags);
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
	windowTags[3].ti_Tag		= MUIA_Window_Width;
	windowTags[3].ti_Data		= 426;
	windowTags[4].ti_Tag		= MUIA_Window_Height;
	windowTags[4].ti_Data		= 260;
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

	// Load the initial task/process data
	LoadTasks();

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
	MUI_DisposeObject(app);     /* dispose all objects */
	free(tasks);

	return RETURN_OK;
}
