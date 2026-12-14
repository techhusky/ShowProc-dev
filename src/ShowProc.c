//--------------------------------------------------------------------------------
//	ShowProc - Displays information about active Shell/CLI processes
//
//	Copyright (C) 2025 Matthew Sawyer
//--------------------------------------------------------------------------------
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <proto/dos.h>
#include <proto/exec.h>

#include "ShowProc_rev.h"
#include "ShowProc.h"
#include "ShowProcCore.h"

// Embed version tag into binary
const char* version = VERSTAG;

//--------------------------------------------------------------------------------
// Function prototypes
//--------------------------------------------------------------------------------
int 	ParseCommandLineArgs(Mode* mode, OutFrmt* format, int* start, int* finish, char* cmd_pat);
BOOL 	SanitizeCommandName(char* cleanName, const char* dirtyName);
int 	PrintCliEntries(OutFrmt format, int start, int finish);
int 	PrintSystemEntries(OutFrmt format);
void	PrintCliEntry(const SPTaskInfo* ti, OutFrmt format);
void	PrintSystemEntry(const SPTaskInfo* ti, OutFrmt format, int* rc);
void	PrintTableHeader(OutFrmt format, BOOL isCli);


//--------------------------------------------------------------------------------
//	main()
//--------------------------------------------------------------------------------
int main(void)
{
	Mode 	mode = MODE_SYSTEM;				// Default to system tasks/processes only
	OutFrmt format = FORMAT_VERBOSE;		// Default to verbose output
	int		start = 1;						// Process number to start with
	int		finish = -1;					// Process number to finish with (set later)
 	char	cmd_pat[MAX_CMD_NAME_LEN + 1];	// Command pattern for COMMAND argument
	BYTE	prev_program_pri = 0;			// Program priority before we change it
	int		rc;

	// Check minimum Kickstart & AmigaOS version requirements
	if (SPCheckRequirements() == FALSE)
		return RETURN_FAIL;

	// Set the program name for our own process
	SetProgramName(PROGRAM);

	// Parse command line arguments
	rc = ParseCommandLineArgs(&mode, &format, &start, &finish, cmd_pat);
	if (rc != RETURN_OK)
		goto exit;

	// Capture current program priority & set the priority a bit higher to reduce
	// the risk of changes occurring while reading task/process & CLI info
	prev_program_pri = SetTaskPri(FindTask(NULL), PROGRAM_PRIORITY);

	// Print out Shell/CLI processes
	if (mode == MODE_ALL || mode == MODE_CLI)
	{
		if (format == FORMAT_COMMAND) {
			// COMMAND mode: find the first matching CLI & print only its number,
			// matching the output of STATUS
			long cliNum = SPFindCliCommand(start, finish, cmd_pat);
			if (cliNum > 0) {
				Printf("%2ld\n", cliNum);
				rc = RETURN_OK;
			} else {
				rc = RETURN_WARN;
			}
		} else {
			// Only print section header if we're showing both system & CLI processes
			if (mode == MODE_ALL)
				Printf("\n%s\n", STR_CLI_HEADING);

			rc = PrintCliEntries(format, start, finish);
			if (rc != RETURN_OK)
				goto exit;
		}
	}

	// Print out system tasks/processes
	if (mode == MODE_ALL || mode == MODE_SYSTEM)
	{
		// Only print section header if we're showing both system & CLI processes
		// and format is not COMMAND
		if (mode == MODE_ALL && format != FORMAT_COMMAND)
			Printf("\n%s\n", STR_SYS_HEADING);

		rc = PrintSystemEntries(format);
		if (rc != RETURN_OK)
			goto exit;
	}

exit:
	// Restore previous program priority
	SetTaskPri(FindTask(NULL), prev_program_pri);

	return rc;
}


//--------------------------------------------------------------------------------
//	Parses command line arguments
//--------------------------------------------------------------------------------
int ParseCommandLineArgs(Mode* mode, OutFrmt* format, int* start, int* finish, char* cmd_pat)
{
	struct 	RDArgs*	rdargs;
 	long	opts[OPT_COUNT] = {0};
	int		rc = RETURN_OK;

	// Parse command line arguments
	rdargs = ReadArgs(TEMPLATE, opts, NULL);

	if (rdargs == NULL) {
		PrintFault(IoErr(), NULL);
		rc = RETURN_FAIL;
		goto cleanup;
	}

	// VERSION argument
	if (opts[OPT_VERSION]) {
		Printf("%s", VSTRING);
		rc = RETURN_WARN;  // Not an error, but we want to exit after showing version
		goto cleanup;
	}

	// Determine mode based on arguments received
	if (opts[OPT_CLI])		*mode = MODE_CLI;				// CLI processes only
	if (opts[OPT_SYS])		*mode = MODE_SYSTEM;			// System processes only
	if (opts[OPT_ALL])		*mode = MODE_ALL;				// All processes (default)

	// Determine output format based on arguments received
	if (opts[OPT_SHORT])	*format = FORMAT_SHORT;
	if (opts[OPT_TCB])		*format = FORMAT_TCB;			// Overrides SHORT and CLI/ALL
	if (opts[OPT_FULL])		*format = FORMAT_VERBOSE;		// Overrides SHORT, CLI/ALL and TCB

	// Handle the PROCESS argument
	if (opts[OPT_PROCESS]) {
		*mode = MODE_CLI;									// PROCESS only applies to CLI processes
		*start = *finish = *((long*)opts[OPT_PROCESS]);
		if (*start < 1 || *start > 999) {
			Printf("%s\n", STR_INV_PROC_NUM);
			rc = RETURN_FAIL;
			goto cleanup;
		}
	}

	// If the user didn't specify a specific process, set finish to the max number of
	// CLIs, but limit to 999 to match the max width of the process number field
	if (*start != *finish)
		*finish = MaxCli() > 1000 ? 999 : MaxCli() - 1;  	// -1 because last one is NULL

	// If COMMAND argument is given, override mode & format
	if (opts[OPT_COMMAND]) {
		*mode = MODE_CLI;									// Command search only applies to CLI processes
		*format = FORMAT_COMMAND;							// Overrides all other formats
		if (!SanitizeCommandName(cmd_pat, (char*)opts[OPT_COMMAND])) {
			rc = RETURN_FAIL;
			goto cleanup;
		}
		*start = 1;
		*finish = MaxCli() > 1000 ? 999 : MaxCli() - 1;  	// Search all CLIs
	}

cleanup:

	if (rdargs)
		FreeArgs(rdargs);

	return rc;
}


//--------------------------------------------------------------------------------
// Sanitizes/validates the specified command name
// Returns TRUE if the name is valid after sanitization, FALSE otherwise.
//--------------------------------------------------------------------------------
BOOL SanitizeCommandName(char* cleanName, const char* dirtyName)
{
	// Validate parameters
	if (dirtyName == NULL || strlen(dirtyName) == 0 || strlen(dirtyName) > MAX_CMD_NAME_LEN) {
		Printf("%s\n", STR_ERR_INV_CMD_NAME);
		return FALSE;
	}

	if (cleanName == NULL) {
		Printf("%s: %s\n", STR_ERR_INV_POINTER, "cleanName");
		return FALSE;
	}

	// Copy the dirty name to the clean name buffer
	strncpy(cleanName, dirtyName, MAX_CMD_NAME_LEN);
	cleanName[MAX_CMD_NAME_LEN] = '\0';				// Ensure null termination

	// ReadArgs already filters out invalid characters, so we don't need to do
	// that here. Instead, we can just check for a trailing colon & remove it.
	if (cleanName[strlen(cleanName) - 1] == ':') {
		cleanName[strlen(cleanName) - 1] = '\0';
	}

	return TRUE;
}


//--------------------------------------------------------------------------------
//	Prints the table header (top, bottom & divider lines) for the given format.
//--------------------------------------------------------------------------------
void PrintTableHeader(OutFrmt format, BOOL isCli)
{
	switch (format) {
		case FORMAT_VERBOSE:
			if (isCli) {
				Printf(CLI_VERBOSE, CLI_VERBOSE_TOP);
				Printf(CLI_VERBOSE, CLI_VERBOSE_BOT);
				Printf(CLI_VERBOSE, CLI_VERBOSE_DIV);
			} else {
				Printf(SYS_VERBOSE, SYS_VERBOSE_TOP);
				Printf(SYS_VERBOSE, SYS_VERBOSE_BOT);
				Printf(SYS_VERBOSE, SYS_VERBOSE_DIV);
			}
			break;
		case FORMAT_TCB:
			if (isCli) {
				Printf(CLI_TCB, CLI_TCB_TOP);
				Printf(CLI_TCB, CLI_TCB_BOT);
				Printf(CLI_TCB, CLI_TCB_DIV);
			} else {
				Printf(SYS_TCB, SYS_TCB_TOP);
				Printf(SYS_TCB, SYS_TCB_BOT);
				Printf(SYS_TCB, SYS_TCB_DIV);
			}
			break;
		case FORMAT_SHORT:
			if (isCli) {
				Printf(CLI_SHORT, CLI_SHORT_TOP);
				Printf(CLI_SHORT, CLI_SHORT_BOT);
				Printf(CLI_SHORT, CLI_SHORT_DIV);
			} else {
				Printf(SYS_SHORT, SYS_SHORT_TOP);
				Printf(SYS_SHORT, SYS_SHORT_BOT);
				Printf(SYS_SHORT, SYS_SHORT_DIV);
			}
			break;
		default:
			// Shouldn't get here
			break;
	}
}


//--------------------------------------------------------------------------------
//	Collects and prints information about Shell/CLI processes
//--------------------------------------------------------------------------------
int PrintCliEntries(OutFrmt format, int start, int finish)
{
	SPTaskInfo*	entries;
	UBYTE		aborted = FALSE;
	int			maxEntries, count, i;

	maxEntries = finish - start + 1;
	if (maxEntries < 1)
		maxEntries = 1;

	entries = (SPTaskInfo*)malloc(maxEntries * sizeof(SPTaskInfo));
	if (entries == NULL) {
		Printf("%s\n", STR_ERR_NOMEM);
		return RETURN_FAIL;
	}

	// Print table header
	PrintTableHeader(format, TRUE);

	// Collect the CLI process info
	count = SPCollectCli(entries, maxEntries, start, finish, &aborted);
	if (count < 0) {
		free(entries);
		return RETURN_FAIL;
	}

	// Print each entry
	for (i = 0; i < count; i++)
		PrintCliEntry(&entries[i], format);

	// Check for Ctrl-C break
	if (aborted)
		PrintFault(ERROR_BREAK, NULL);

	free(entries);

	return RETURN_OK;
}


//--------------------------------------------------------------------------------
//	Collects and prints information about system tasks & processes
//--------------------------------------------------------------------------------
int PrintSystemEntries(OutFrmt format)
{
	SPTaskInfo*	entries;
	UBYTE		aborted = FALSE;
	int			maxEntries, count, i;
	int			rc = RETURN_OK;

	// Print table header
	PrintTableHeader(format, FALSE);

	// Size the buffer for the number of system tasks/processes
	maxEntries = SPCountSystemTasks();
	if (maxEntries < 1)
		maxEntries = 1;

	entries = (SPTaskInfo*)malloc(maxEntries * sizeof(SPTaskInfo));
	if (entries == NULL) {
		Printf("%s\n", STR_ERR_NOMEM);
		return RETURN_FAIL;
	}

	// Collect the task/process info
	count = SPCollectSystem(entries, maxEntries, &aborted);
	if (count < 0) {
		switch (count) {
			case SP_ERR_OWN_PROCESS:
				Printf("%s\n", STR_ERR_GET_OWN_PROC);
				break;
			case SP_ERR_OWN_CLI:
				Printf("%s\n", STR_ERR_GET_CLI);
				break;
			case SP_ERR_TASK_LIST:
			default:
				Printf("%s\n", STR_INV_TASK_LIST);
				break;
		}
		free(entries);
		return RETURN_FAIL;
	}

	// Print each entry
	for (i = 0; i < count; i++)
		PrintSystemEntry(&entries[i], format, &rc);

	// Check for Ctrl-C break
	if (aborted)
		PrintFault(ERROR_BREAK, NULL);

	free(entries);

	return rc;
}


//--------------------------------------------------------------------------------
//	Prints a single Shell/CLI process entry.
//--------------------------------------------------------------------------------
void PrintCliEntry(const SPTaskInfo* ti, OutFrmt format)
{
	// Requested process does not exist
	if (ti->ti_Flags == SP_FLG_NO_PROCESS) {
		Printf(" %3.3ld %s\n", ti->ti_Num, STR_NO_PROCESS);
		return;
	}

	// CLI info could not be read
	if (ti->ti_Flags == SP_FLG_NO_CLI) {
		Printf(" %s\n", STR_ERR_GET_CLI);
		return;
	}

	// CLI number
	Printf(" %3.3ld", ti->ti_Num);

	// Command name if not TCB format
	if (format != FORMAT_TCB) {
		if (ti->ti_CmdName[0] != '\0')
			Printf(" %-33.33s", ti->ti_CmdName);
		else
			Printf(" %-33.33s", STR_NO_COMMAND);
	}

	// Print the rest of the process details if not SHORT format
	if (format != FORMAT_SHORT)
	{
		// Priority
		Printf(" %4.4ld", ti->ti_Pri);
		// Global vector
		Printf(" %4.4ld", ti->ti_GlobVec);
		// Stack usage
		Printf(" %6.6ld", ti->ti_StackUsed);
		// Total stack size
		Printf(" %6.6ld", ti->ti_StackSize);
		// Failat level
		Printf(" %4.4ld", ti->ti_FailLevel);
		// Last return code
		Printf(" %3.3ld", ti->ti_ReturnCode);
		// Background process?
		Printf(" %4.3s", ti->ti_Background ? STR_YES : STR_NO);
	}

	// End of the line
	Printf("\n");
}


//--------------------------------------------------------------------------------
//	Prints a single system task/process entry.
//--------------------------------------------------------------------------------
void PrintSystemEntry(const SPTaskInfo* ti, OutFrmt format, int* rc)
{
	// CLI info could not be read
	if (ti->ti_Flags == SP_FLG_NO_CLI) {
		Printf(" %3.3ld", ti->ti_Num);
		Printf(" %s\n", STR_ERR_GET_CLI);
		Printf("\n");
		*rc = RETURN_FAIL;
		return;
	}

	// Unknown node type
	if (ti->ti_Flags == SP_FLG_BAD_TYPE) {
		Printf(" %3.3ld", ti->ti_Num);
		Printf("%s\n", STR_INV_TASK_TYPE);
		Printf("\n");
		return;
	}

	// Task/Process counter
	Printf(" %3.3ld", ti->ti_Num);

	// Print name if not TCB mode (33 matches the header's name column)
	if (format != FORMAT_TCB)
		Printf(" %-33.33s", SPTaskDisplayName(ti));

	// Print the rest of the process details if not SHORT mode
	if (format != FORMAT_SHORT)
	{
		// Priority
		Printf(" %4.4ld", ti->ti_Pri);
		// Type
		Printf("  %-2.2s", ti->ti_Type == 'P' ? "P" : "T");
		// CLI number (unless 0 which means not a CLI process)
		if (ti->ti_CliNum != 0)
			Printf(" %3.3ld", ti->ti_CliNum);
		else
			Printf(" %3.3s", "");
		// Current state
		Printf(" %5.5s", SPGetStateName(ti->ti_State));
		// Used stack size
		Printf(" %6.6ld", ti->ti_StackUsed);
		// Total stack size
		Printf(" %6.6ld", ti->ti_StackSize);
	}

	// End of the line
	Printf("\n");
}
