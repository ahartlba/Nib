#pragma once
#include <string>
#include <utility>
#include <vector>

// The menus, as a title with labels and commands. An empty label is a separator.
struct MenuGroup { std::string title; std::vector<std::pair<const char*, const char*>> items; };
inline std::vector<MenuGroup> appMenus() {
    return {
        {"File", {
            {"New File", "workbench.action.files.newUntitledFile"}, {"New Jupyter Notebook", "ipynb.newUntitledIpynb"}, {"New Window", "workbench.action.newWindow"}, {"", ""},
            {"Open\u2026", "workbench.action.files.openFileFolder"}, {"Open Recent Folder\u2026", "workbench.action.openRecent"}, {"Connect over SSH\u2026", "remote.connect"}, {"Attach to Container\u2026", "container.attach"}, {"Reopen Folder in Container", "container.reopen"}, {"", ""},
            {"Save", "workbench.action.files.save"}, {"Save As\u2026", "workbench.action.files.saveAs"}, {"Save All", "workbench.action.files.saveAll"},
            {"", ""}, {"Close Tab", "workbench.action.closeActiveEditor"}, {"Close Window", "workbench.action.closeWindow"},
        }},
        {"Edit", {
            {"Undo", "undo"}, {"Redo", "redo"}, {"", ""},
            {"Cut", "editor.action.clipboardCutAction"}, {"Copy", "editor.action.clipboardCopyAction"}, {"Paste", "editor.action.clipboardPasteAction"},
            {"", ""}, {"Find", "actions.find"}, {"Replace", "editor.action.startFindReplaceAction"},
            {"Search in Files", "workbench.action.findInFiles"}, {"Replace in Files", "workbench.action.replaceInFiles"}, {"", ""}, {"Toggle Line Comment", "editor.action.commentLine"},
            {"Toggle Block Comment", "editor.action.blockComment"}, {"Format Document", "editor.action.formatDocument"}, {"Insert Snippet\u2026", "editor.action.insertSnippet"}, {"Configure Snippets\u2026", "workbench.action.openSnippets"},
        }},
        {"Selection", {
            {"Select All", "editor.action.selectAll"}, {"Expand Selection", "editor.action.smartSelect.expand"}, {"Shrink Selection", "editor.action.smartSelect.shrink"},
            {"", ""}, {"Copy Line Up", "editor.action.copyLinesUpAction"}, {"Copy Line Down", "editor.action.copyLinesDownAction"},
            {"Move Line Up", "editor.action.moveLinesUpAction"}, {"Move Line Down", "editor.action.moveLinesDownAction"}, {"", ""},
            {"Add Cursor Above", "editor.action.insertCursorAbove"}, {"Add Cursor Below", "editor.action.insertCursorBelow"}, {"Add Next Occurrence", "editor.action.addSelectionToNextFindMatch"},
            {"Select All Occurrences", "editor.action.selectHighlights"},
        }},
        {"View", {
            {"Command Palette\u2026", "workbench.action.showCommands"}, {"", ""}, {"File Tree", "workbench.action.toggleSidebarVisibility"},
            {"Fold", "editor.fold"}, {"Unfold", "editor.unfold"}, {"Fold All", "editor.foldAll"}, {"Unfold All", "editor.unfoldAll"}, {"", ""},
            {"Problems", "workbench.actions.view.problems"}, {"Terminal", "workbench.action.terminal.toggleTerminal"}, {"New Terminal", "workbench.action.terminal.new"}, {"New Terminal in This Pane", "workbench.action.createTerminalEditor"},
            {"", ""}, {"Split Right", "workbench.action.splitEditor"}, {"Split Down", "workbench.action.splitEditorDown"}, {"Markdown Preview Beside the Text", "markdown.showPreviewToSide"},
            {"Make Panes Equal", "workbench.action.evenEditorWidths"}, {"", ""}, {"Larger Text", "workbench.action.zoomIn"},
            {"Smaller Text", "workbench.action.zoomOut"}, {"Reset Text Size", "workbench.action.zoomReset"}, {"", ""},
            {"Full Screen", "workbench.action.toggleFullScreen"},
        }},
        {"Go", {
            {"Go to File\u2026", "workbench.action.quickOpen"}, {"Go to Symbol\u2026", "workbench.action.gotoSymbol"}, {"Go to Symbol in Project\u2026", "workbench.action.showAllSymbols"}, {"Go to Line\u2026", "workbench.action.gotoLine"},
            {"", ""}, {"Back", "workbench.action.navigateBack"}, {"Forward", "workbench.action.navigateForward"},
            {"", ""}, {"Go to Definition", "editor.action.revealDefinition"}, {"Find All References", "editor.action.goToReferences"},
            {"Rename Symbol", "editor.action.rename"}, {"Quick Fix\u2026", "editor.action.quickFix"}, {"", ""}, {"Next Problem", "editor.action.marker.nextInFiles"},
        }},
        {"Run", {
            {"Start or Continue", "workbench.action.debug.start"}, {"Choose What to Start\u2026", "workbench.action.debug.selectandstart"}, {"Pause", "workbench.action.debug.pause"}, {"Stop", "workbench.action.debug.stop"}, {"", ""},
            {"Step Over", "workbench.action.debug.stepOver"}, {"Step Into", "workbench.action.debug.stepInto"}, {"Step Out", "workbench.action.debug.stepOut"}, {"Run to the Caret", "editor.debug.action.runToCursor"}, {"", ""},
            {"Set or Remove a Breakpoint", "editor.debug.action.toggleBreakpoint"}, {"Breakpoint With a Condition\u2026", "editor.debug.action.conditionalBreakpoint"}, {"", ""},
            {"Run All Tests", "testing.runAll"}, {"Run Tests in This File", "testing.runCurrentFile"}, {"Run the Test at the Caret", "testing.runAtCursor"},
        }},
        {"Notebook", {
            {"Run Cell", "notebook.cell.execute"}, {"Run Cell and Select Below", "notebook.cell.executeAndSelectBelow"}, {"Run All Cells", "notebook.execute"},
            {"", ""}, {"Interrupt", "notebook.cancelExecution"}, {"Restart Kernel", "jupyter.restartkernel"}, {"Restart Kernel and Run All Cells", "jupyter.restartkernelandrunallcells"}, {"Shut Down Kernel", "notebook.stopKernel"},
            {"", ""}, {"Insert Code Cell Below", "notebook.cell.insertCodeCellBelow"}, {"Insert Markdown Cell Below", "notebook.cell.insertMarkdownCellBelow"}, {"Split Cell", "notebook.cell.split"}, {"Join With Next Cell", "notebook.cell.joinBelow"},
            {"Move Cell Up", "notebook.cell.moveUp"}, {"Move Cell Down", "notebook.cell.moveDown"}, {"Delete Cell", "notebook.cell.delete"},
            {"", ""}, {"Clear All Outputs", "notebook.clearAllCellsOutputs"},
        }},
        {"Git", {
            {"Source Control", "workbench.view.scm"}, {"Commit Graph", "git.graph"}, {"Go to Changed File\u2026", "git.changedFiles"}, {"", ""},
            {"Commit", "git.commit"}, {"Push", "git.push"}, {"Pull", "git.pull"}, {"", ""},
            {"Switch Branch\u2026", "git.checkout"}, {"Create Branch\u2026", "git.branch"}, {"Stash Changes", "git.stash"}, {"Bring Back the Last Stash", "git.stashPop"}, {"Merge Branch\u2026", "git.merge"}, {"Rebase onto a Branch\u2026", "git.rebase"}, {"", ""},
            {"Stage This Part of the File", "git.stageSelectedRanges"}, {"Unstage This Part of the File", "git.unstageSelectedRanges"},
            {"", ""}, {"Show Changes in This File", "git.openChange"}, {"Show All Changes", "git.openAllChanges"},
            {"", ""}, {"File History\u2026", "gitlens.showQuickFileHistory"}, {"Recent Commits\u2026", "gitlens.showQuickRepoHistory"},
            {"Show Commit of This Line", "gitlens.showQuickCommitDetails"}, {"", ""}, {"Next Change", "workbench.action.editor.nextChange"},
            {"Previous Change", "workbench.action.editor.previousChange"}, {"Revert Change at Caret", "git.revertSelectedRanges"}, {"", ""},
            {"Authors Beside the Text", "gitlens.toggleFileBlame"}, {"Note After the Line", "gitlens.toggleLineBlame"},
        }},
    };
}
