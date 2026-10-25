#pragma once

class QComboBox;

// Makes a dropdown searchable: type any part of an entry to filter the list (case-insensitive), pick
// from the filtered popup, or open the full list with the arrow. Leaving the box with text that is not
// an entry puts the current choice back, so a half-typed search never becomes the value. The popup is
// wide enough for long modifier lines and shows the full text as a tooltip.
void makeSearchable(QComboBox* box);
