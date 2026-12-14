//--------------------------------------------------------------------------------
//	ShowProcCore - Shared data collection for ShowProc front ends
//
//	Copyright (C) 2025 Matthew Sawyer
//--------------------------------------------------------------------------------
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/utility.h>
#include <proto/wb.h>

// vbcc's C library has no stricmp(), so use utility.library's Stricmp()
#ifdef __VBCC__
#define stricmp(a, b) Stricmp((STRPTR)(a), (STRPTR)(b))
#endif

#include "ShowProc.h"
#include "ShowProcCore.h"

// Stock SAS/C 6.58 headers (NDK 3.9 era) don't pull in exec/execbase.h from
// proto/exec.h; include it here for the complete ExecBase definition. Newer
// header chains already include it (same guard), so this is a no-op there.
#include <exec/execbase.h>

// Stock SAS/C 6.58 headers only declare SysBase when __USE_SYSBASE is defined.
// Declare it here so the core builds with either header generation; identical
// extern declarations in newer headers are compatible with this one.
extern struct ExecBase *SysBase;

//--------------------------------------------------------------------------------
// Function prototypes
//--------------------------------------------------------------------------------
static BYTE	bstrlen(BSTR bstring);
static size_t bstr2cstr(BSTR bstring, char* buffer, size_t bufsize);
static void	fillTaskCommon(SPTaskInfo* ti, struct Task* task);
static void	fillProcessCommon(SPTaskInfo* ti, struct Process* process);
static BOOL	fillCliInfo(SPTaskInfo* ti, struct Process* process);


//--------------------------------------------------------------------------------
//	Checks that the Kickstart and Workbench versions meet the minimum requirements.
//	Returns TRUE if requirements are met, FALSE otherwise.
//--------------------------------------------------------------------------------
BOOL SPCheckRequirements(void)
{
	// Check Kickstart version
	if (SysBase->LibNode.lib_Version < KICKSTART_MIN_VER) {
		Printf("%s\n", STR_KS_TOO_OLD);
		return FALSE;
	}

	// Check Workbench version
	if (WorkbenchBase->lib_Version < OS_MIN_VER) {
		Printf("%s\n", STR_OS_TOO_OLD);
		return FALSE;
	}

	return TRUE;
}


//--------------------------------------------------------------------------------
//	Returns a string representation of the task/process state.
//--------------------------------------------------------------------------------
char* SPGetStateName(UBYTE state)
{
	switch (state) {
		case TS_INVALID:
			return STR_STATE_INVALID;
		case TS_ADDED:
			return STR_STATE_ADDED;
		case TS_RUN:
			return STR_STATE_RUN;
		case TS_READY:
			return STR_STATE_READY;
		case TS_WAIT:
			return STR_STATE_WAIT;
		case TS_EXCEPT:
			return STR_STATE_EXCEPT;
		case TS_REMOVED:
			return STR_STATE_REMOVED;
		default:
			return STR_STATE_UNDEFINED;
	}
}


//--------------------------------------------------------------------------------
//	Returns the display name for a system task/process entry:
//	the command name for CLI processes that have one, otherwise the task name.
//--------------------------------------------------------------------------------
const char* SPTaskDisplayName(const SPTaskInfo* ti)
{
	if (ti->ti_Type == 'P' && ti->ti_CliNum != 0 && ti->ti_CmdName[0] != '\0')
		return ti->ti_CmdName;

	return ti->ti_TaskName;
}


//--------------------------------------------------------------------------------
// Checks if the given command pattern matches the command name.
// Returns TRUE if it matches, FALSE if it doesn't or if there's an error.
//--------------------------------------------------------------------------------
BOOL SPCmdMatch(BSTR cmd_name, const char* cmd_pat)
{
	// ParsePatternNoCase() docs say to make pattern buffer at least double the
	// length of the string to match + 2
	char	pattern[258] = {0};
	char 	cmd[128] = {0};
	long	result;

	// Validate parameters
	if (cmd_name == 0 || cmd_pat == NULL || bstrlen(cmd_name) <= 0 || strlen(cmd_pat) <= 0)
		return FALSE;

	// Convert the command name from a BSTR to a C string
	if (bstr2cstr(cmd_name, cmd, sizeof(cmd)) == (size_t)-1) {
		Printf(" %s\n", STR_ERR_GET_CMD);
		return FALSE;
	}

	// Check if the user-supplied command string contains any wildcards
	result = ParsePatternNoCase((char*)cmd_pat, pattern, sizeof(pattern));

	// Invalid pattern
	if (result == -1) {
		Printf("%s\n", STR_INV_CMD_PAT);
		return FALSE;
	}

	// Wildcards found
	if (result == 1)
		return MatchPatternNoCase(pattern, cmd);

	// No wildcards, do a simple string compare
	if (result == 0)
		if (stricmp(cmd, cmd_pat) == 0)
			return TRUE;

	// No match was found
	return FALSE;
}


//--------------------------------------------------------------------------------
//	Fills the fields common to tasks and processes.
//--------------------------------------------------------------------------------
static void fillTaskCommon(SPTaskInfo* ti, struct Task* task)
{
	ti->ti_Pri		= task->tc_Node.ln_Pri;
	ti->ti_Task		= (APTR)task;
	ti->ti_State	= task->tc_State;
	ti->ti_StackUsed = (long)task->tc_SPUpper - (long)task->tc_SPReg;
	ti->ti_StackSize = (long)task->tc_SPUpper - (long)task->tc_SPLower;
	// ln_Name is a plain C string in this NDK (not a BCPL string)
	if (task->tc_Node.ln_Name != NULL) {
		strncpy(ti->ti_TaskName, task->tc_Node.ln_Name, SP_NAME_LEN - 1);
		ti->ti_TaskName[SP_NAME_LEN - 1] = '\0';
	}
}


//--------------------------------------------------------------------------------
//	Fills the fields common to processes (task fields + CLI number).
//--------------------------------------------------------------------------------
static void fillProcessCommon(SPTaskInfo* ti, struct Process* process)
{
	fillTaskCommon(ti, (struct Task*)process);
	ti->ti_Type		= 'P';
	ti->ti_CliNum	= process->pr_TaskNum;
}


//--------------------------------------------------------------------------------
//	Fills the CLI-specific fields of a process.
//	Returns FALSE if the CLI info is not available.
//--------------------------------------------------------------------------------
static BOOL fillCliInfo(SPTaskInfo* ti, struct Process* process)
{
	struct CommandLineInterface* cli;

	cli = (struct CommandLineInterface*) BADDR(process->pr_CLI);
	if (cli == NULL)
		return FALSE;

	// Copy the command name (may be empty)
	bstr2cstr(cli->cli_CommandName, ti->ti_CmdName, SP_NAME_LEN);

	ti->ti_GlobVec	= process->pr_GlobVec ? *(long*)process->pr_GlobVec : 0;
	ti->ti_FailLevel = cli->cli_FailLevel;
	ti->ti_ReturnCode = cli->cli_ReturnCode;
	ti->ti_Background = cli->cli_Background ? TRUE : FALSE;

	return TRUE;
}


//--------------------------------------------------------------------------------
//	Collects Shell/CLI processes in the range [start, finish].
//	Returns the number of entries collected, or a negative SP_ERR_* code.
//--------------------------------------------------------------------------------
int SPCollectCli(SPTaskInfo* entries, int maxEntries, int start, int finish, UBYTE* aborted)
{
	struct 	Process*	process;
	long 	num;
	int		count = 0;
	SPTaskInfo*	ti;

	if (aborted != NULL)
		*aborted = FALSE;

	if (entries == NULL || maxEntries <= 0)
		return 0;

	// Per the Amiga DOS library docs, FindCliProc() is normally used with Forbid()
	Forbid();
	{
		// Loop through all the CLIs
		for (num = start; num <= finish && count < maxEntries; num++)
		{
			// Process struct has the stack size & pointer to the CLI struct
			process = FindCliProc(num);

			if (process == NULL) {
				// If the user requested a specific process number, record it so
				// the front end can show an error message. If we're scanning all
				// processes, just skip it.
				if (start == finish) {
					ti = &entries[count++];
					memset(ti, 0, sizeof(SPTaskInfo));
					ti->ti_Num	= num;
					ti->ti_Flags	= SP_FLG_NO_PROCESS;
				}
				continue;	// Go to next process
			}

			ti = &entries[count];
			memset(ti, 0, sizeof(SPTaskInfo));
			ti->ti_Num = num;
			ti->ti_Type = 'P';

			if (fillCliInfo(ti, process) == FALSE) {
				// CLI info not available
				ti->ti_Flags = SP_FLG_NO_CLI;
				fillProcessCommon(ti, process);
				count++;
				continue;
			}

			fillProcessCommon(ti, process);
			count++;

			// Check for Ctrl-C break
			if (CheckSignal(SIGBREAKF_CTRL_C)) {
				if (aborted != NULL)
					*aborted = TRUE;
				break;	// Exit the for loop
			}
		}
	} // End Forbid() section
	Permit();

	return count;
}


//--------------------------------------------------------------------------------
//	Returns the number of system task/process entries (for buffer sizing).
//--------------------------------------------------------------------------------
int SPCountSystemTasks(void)
{
	struct 	Node*	node;
	struct 	List*	taskList;
	int		count = 1;	// Include our own process
	int		i;

	Forbid();
	{
		for (i = 0; i < 2; i++) {
			taskList = i == 0 ? &SysBase->TaskReady : &SysBase->TaskWait;
			if (taskList == NULL)
				continue;

			node = taskList->lh_Head;
			while (node->ln_Succ != NULL) {
				count++;
				node = node->ln_Succ;
			}
		}
	} // End Forbid() section
	Permit();

	return count;
}


//--------------------------------------------------------------------------------
//	Collects system tasks & processes (own process first, then TaskReady/TaskWait).
//	Returns the number of entries collected, or a negative SP_ERR_* code.
//--------------------------------------------------------------------------------
int SPCollectSystem(SPTaskInfo* entries, int maxEntries, UBYTE* aborted)
{
	struct 	Node*	node;
	struct 	Task*	task;
	struct 	Process*	process;
	struct 	List*	taskList;
	int		count = 0;
	int		i;
	BOOL	stop = FALSE;
	SPTaskInfo*	ti;

	if (aborted != NULL)
		*aborted = FALSE;

	if (entries == NULL || maxEntries <= 0)
		return 0;

	// Get our own process structure
	process = (struct Process*)FindTask(NULL);
	if (process == NULL)
		return SP_ERR_OWN_PROCESS;

	Forbid();
	{
		// First entry is this process.  A Workbench-launched process has no
		// CLI (pr_CLI == NULL); that is not an error, so mark it no-CLI like
		// any other non-CLI process instead of failing the whole collection.
		ti = &entries[count++];
		memset(ti, 0, sizeof(SPTaskInfo));
		ti->ti_Num = count;
		fillProcessCommon(ti, process);
		if (fillCliInfo(ti, process) == FALSE)
			ti->ti_Flags = SP_FLG_NO_CLI;

		// Traverse the ready & wait task lists
		for (i = 0; i < 2 && !stop; i++)
		{
			taskList = i == 0 ? &SysBase->TaskReady : &SysBase->TaskWait;
			if (taskList == NULL) {
				Permit();
				return SP_ERR_TASK_LIST;
			}

			node = taskList->lh_Head;
			while (node->ln_Succ != NULL && count < maxEntries)
			{
				ti = &entries[count];
				memset(ti, 0, sizeof(SPTaskInfo));
				ti->ti_Num = count + 1;

				// Determine what type of node this is (i.e. task or process)
				switch (node->ln_Type)
				{
					case NT_TASK:
						// Cast the Node pointer to a Task pointer
						task = (struct Task*)node;
						ti->ti_Type = 'T';
						fillTaskCommon(ti, task);
						break;

					case NT_PROCESS:
						process = (struct Process*)node;
						fillProcessCommon(ti, process);

						// TaskNum is 0 if not a CLI process
						if (process->pr_TaskNum != 0) {
							if (fillCliInfo(ti, process) == FALSE)
								ti->ti_Flags = SP_FLG_NO_CLI;
						}
						break;

					default:
						ti->ti_Flags = SP_FLG_BAD_TYPE;
						break;
				}

				count++;

				// Move to next task
				node = node->ln_Succ;

				// Check for Ctrl-C break
				if (CheckSignal(SIGBREAKF_CTRL_C)) {
					if (aborted != NULL)
						*aborted = TRUE;
					stop = TRUE;
					break;  // Exit the while loop
				}
			}
		}
	} // End Forbid() section
	Permit();

	return count;
}


//--------------------------------------------------------------------------------
//	Returns the CLI number of the first process whose command name matches the
//	pattern, or 0 if there is no match.
//--------------------------------------------------------------------------------
long SPFindCliCommand(int start, int finish, const char* cmd_pat)
{
	struct 	Process*	process;
	struct 	CommandLineInterface*	cli;
	long	num;
	long	found = 0;

	// Per the Amiga DOS library docs, FindCliProc() is normally used with Forbid()
	Forbid();
	{
		for (num = start; num <= finish; num++)
		{
			process = FindCliProc(num);

			if (process == NULL)
				continue;	// Skip empty CLI slots

			// Convert BPTR to CommandLineInterface pointer
			cli = (struct CommandLineInterface*) BADDR(process->pr_CLI);
			if (cli == NULL) {
				Printf(" %s\n", STR_ERR_GET_CLI);
				continue;
			}

			if (SPCmdMatch(cli->cli_CommandName, cmd_pat)) {
				found = num;
				break;	// Exit the for loop
			}
		}
	} // End Forbid() section
	Permit();

	return found;
}


//--------------------------------------------------------------------------------
//	Returns the length of a BCPL string or -1 on error.
//--------------------------------------------------------------------------------
static BYTE bstrlen(BSTR bstring)
{
	char* str;

	// If the BCPL string pointer is NULL or the pointer conversion to C string
	// failed, return -1
	if (bstring == 0 || (str = BADDR(bstring)) == NULL)
		return -1;

	// Return the length of the BCPL string (first byte is length)
	return str[0];
}


//--------------------------------------------------------------------------------
//	Converts a BCPL string to a C string.
//	Returns the length of the converted string or -1 on error.
//--------------------------------------------------------------------------------
static size_t bstr2cstr(BSTR bstring, char* buffer, size_t bufsize)
{
	char* 	str;
	size_t 	len;

	// If the BCPL string pointer is NULL or the pointer
	// conversion failed, return -1
	if (bstring == 0 || (str = BADDR(bstring)) == NULL)
		return (size_t) -1;

	// Get the length of the BCPL string (first byte is length)
	len = str[0];

	// Make sure it will fit into the provided buffer
	if (len >= bufsize)
		len = bufsize - 1;

	// Copy the string to the buffer and null terminate it
	memcpy(buffer, str+1, len);
	buffer[len] = '\0';

	// Return the length of the converted string
	return len;
}
