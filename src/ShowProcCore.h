#ifndef SHOWPROCCORE_H
#define SHOWPROCCORE_H

//--------------------------------------------------------------------------------
// ShowProcCore - Shared data collection API for ShowProc front ends
//
// This code is written in C89 style and must remain buildable with SAS/C 6.58
// as well as vbcc. It contains no console- or MUI-specific output logic.
//--------------------------------------------------------------------------------

#include <exec/types.h>
#include <dos/dos.h>

//--------------------------------------------------------------------------------
// Constants
//--------------------------------------------------------------------------------
#define SP_NAME_LEN			256		// Max length of stored task/command names

// Entry flags (SPTaskInfo.ti_Flags)
#define SP_FLG_NONE			0		// Normal entry
#define SP_FLG_NO_PROCESS	1		// Requested CLI process does not exist
#define SP_FLG_NO_CLI		2		// CLI info for this entry could not be read
#define SP_FLG_BAD_TYPE		3		// Unknown node type in task list

// Error codes returned by collection functions (negative values)
#define SP_ERR_OWN_PROCESS	(-1)	// Could not get own process info
#define SP_ERR_OWN_CLI		(-2)	// Could not get own CLI info
#define SP_ERR_TASK_LIST	(-3)	// Task list pointer invalid

//--------------------------------------------------------------------------------
// Task/process information record
//--------------------------------------------------------------------------------
typedef struct SPTaskInfo {
	long	ti_Num;				// CLI number, or sequential task index
	char	ti_TaskName[SP_NAME_LEN];	// Task name (BCPL string converted to C string)
	char	ti_CmdName[SP_NAME_LEN];	// Command name (empty if none / not a CLI process)
	long	ti_Pri;				// Priority
	char	ti_Type;				// 'T' = task, 'P' = process
	long	ti_CliNum;				// CLI number (0 if not a CLI process)
	UBYTE	ti_State;				// Task state (TS_*)
	long	ti_StackUsed;			// Stack currently in use
	long	ti_StackSize;			// Total stack size
	long	ti_GlobVec;				// Global vector (CLI processes only)
	long	ti_FailLevel;			// Fail level (CLI processes only)
	long	ti_ReturnCode;			// Last return code (CLI processes only)
	BOOL	ti_Background;			// Background process? (CLI processes only)
	UBYTE	ti_Flags;				// SP_FLG_* flags
	APTR	ti_Task;				// Live task pointer (GUI use only)
} SPTaskInfo;

//--------------------------------------------------------------------------------
// Function prototypes
//--------------------------------------------------------------------------------
BOOL	SPCheckRequirements(void);
char*	SPGetStateName(UBYTE state);
const char* SPTaskDisplayName(const SPTaskInfo* ti);
BOOL	SPCmdMatch(BSTR cmd_name, const char* cmd_pat);

// Collects Shell/CLI processes in the range [start, finish].
// Returns the number of entries collected, or a negative SP_ERR_* code.
int		SPCollectCli(SPTaskInfo* entries, int maxEntries, int start, int finish, UBYTE* aborted);

// Returns the number of system task/process entries (for buffer sizing).
int		SPCountSystemTasks(void);

// Collects system tasks & processes (own process first, then TaskReady/TaskWait).
// Returns the number of entries collected, or a negative SP_ERR_* code.
int		SPCollectSystem(SPTaskInfo* entries, int maxEntries, UBYTE* aborted);

// Returns the CLI number of the first process whose command name matches the
// pattern, or 0 if there is no match.
long	SPFindCliCommand(int start, int finish, const char* cmd_pat);

#endif // SHOWPROCCORE_H
