# PQC Wallet Assets

This directory contains assets for the PQC Wallet application.

## Icons

### Desktop Icon
- **File**: `pqcwallet-icon.png`
- **Purpose**: Used for desktop shortcuts and application menu
- **Recommended size**: 128x128 pixels or higher
- **Format**: PNG with transparency support

### Changing the icon

The icon is a 3D render of a steel safe, described in `render_icon.py`. After editing it:

```bash
./generate_icon.sh    # needs Blender and ImageMagick, about one minute
```

Sizes 16 and 32 use a simpler front view, so the wheel stays readable. To use another
picture, replace the `pqcwallet-icon*` files and keep their sizes.

## Other Assets

You can also add other assets here such as:
- Splash screen images
- Additional icons for different contexts
- UI graphics
- Documentation images

## Icon Design Guidelines

For best results, the PQC Wallet icon should:
- Be easily recognizable at small sizes (16x16, 32x32)
- Use clear, simple shapes
- Incorporate security/crypto themes (locks, shields, quantum symbols)
- Work well on both light and dark backgrounds
- Use the application's color scheme

## Example Icon Sources

Free icon resources:
- [IconFinder](https://www.iconfinder.com/) - Free and premium icons
- [Flaticon](https://www.flaticon.com/) - Vector icons
- [Material Design Icons](https://material.io/icons/) - Google's icon set
- [Feather Icons](https://feathericons.com/) - Simple, clean icons

For quantum/crypto themes, search for:
- Lock, shield, security icons
- Quantum, atom, science icons
- Wallet, finance, money icons
- Technology, digital, cyber icons
