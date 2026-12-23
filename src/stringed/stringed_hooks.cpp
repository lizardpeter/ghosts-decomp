// stringed/stringed_hooks.cpp: reading letters from UTF-8 text.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses, with the PS4 server's
// names and prototypes (iw6_ds_ps4, PDB).

int GetGlyphFromUTF8(const unsigned char *input, int *charsUsed);  // gfx_d3d/r_font.cpp

// Store 1404F1540. A byte that isn't UTF-8 is the letter 0, one byte long.
unsigned int SEH_DecodeLetter(const char *text, int *usedCount)
{
	const int letter = GetGlyphFromUTF8((const unsigned char *)text, usedCount);
	if (letter == -1)
	{
		*usedCount = 1;
		return 0;
	}
	return letter;
}

// Store 1404F1E70
unsigned int SEH_ReadCharFromString(const char **text)
{
	int usedCount;
	const unsigned int letter = SEH_DecodeLetter(*text, &usedCount);
	*text += usedCount;
	return letter;
}

// Store 1404F1DD0. The letters a text shows: color codes (^0 to ^;) and line ends don't count.
int SEH_PrintStrlen(const char *string)
{
	if (!string)
		return 0;
	int count = 0;
	while (*string)
	{
		const unsigned int letter = SEH_ReadCharFromString(&string);
		if (letter == '^' && string && *string != '^' && *string >= '0' && *string <= ';')
			string++;
		else if (letter != '\n' && letter != '\r')
			count++;
	}
	return count;
}
