# Known differences in the UI from Veusz

Found on 2026-12-14 by comparing Feusz with Veusz 4.2.1 side by side, on
Windows 11 with Qt 6.9.1 and the windows11 style:
- the main window, with an xy plot selected;
- the Properties pane and every Formatting tab;
- every menu;
- twelve dialogs: Export, Import, Create, Create 2D, Capture, Filter,
  Histogram, Preferences, Custom definitions, Default styles, About and
  Reload.

The differences below are known and not fixed. Some may be intended.

Fixed by the same comparison, not listed below:
- the editing panes' layout, crash and sizes (3349668);
- the setting editors' frames, the Default styles icons, the Capture
  help text and the Preferences width (a6d8f48);
- the Recent buttons of Custom definitions and Default styles.

## Panes

1. **A blank strip left of the Properties pane.** When a widget has a
   grouped setting, such as an xy plot's Color, the pane keeps a column
   at the left for that row's expand arrow. Veusz shows a "+" inside the
   setting's label instead, so it has no strip.
2. **The Data pane's Type column.** Every dataset is shown as "numeric".
   Veusz shows "1D", "2D", "Expression" and so on. In Feusz an
   expression dataset is told apart only by its icon.
3. **No "Opened" message.** Veusz shows "Opened <file>" in the status
   bar after opening a document. Feusz shows nothing.

## Dialogs

4. **Preferences.**
   - There is no "Override system locale settings to show Veusz in
     US/English" option.
   - The tabs are in another order. Veusz: View, File, New documents,
     Colors, Picker, Plugins, External, Security. Feusz: View, Colors,
     File, New documents, Picker, External, Security.
   - There is no Plugins tab, as Feusz doesn't load Veusz plugins from
     files yet.
5. **Default styles: Formatting without tabs.** The Formatting box lists
   the style's settings in one list. Veusz shows them in tabs, as the
   Formatting pane does.
6. **Small dialogs.** Dialogs open at the size their contents need, which
   is often smaller than Veusz's: Reload and Custom definitions, for
   example. Veusz's sizes come from its Qt Designer files.
7. **File names with "/" on Windows.** Export shows file names with "/".
   Veusz shows them with the system's separator, "\", as Import now does
   for files browsed or dropped.
8. **Filter's dataset list.** The name column is narrow, so a name such
   as "sizef" is cut to "si…". The boxes that choose datasets are in the
   name column. Veusz has a separate Select column.

## Menus

9. **File:** Export comes before Print. Veusz has Print first.
10. **Insert:** the widgets are in submenus by kind: Base widgets,
    Plotting widgets, Non-orthogonal, 3D and Annotation. Veusz lists them
    in one menu, with only Shape as a submenu.
11. **Shortcuts that differ:**

    | Action | Feusz | Veusz |
    |---|---|---|
    | Redo | Ctrl+Y | Ctrl+Shift+Z |
    | Copy as Image | Ctrl+Shift+C | Ctrl+Alt+C |
    | Rename | F2 | (none) |

12. **Help:** Example documents is disabled in a development build,
    because the examples are installed only with a package. Python
    Diagnostics is Feusz's own.
