// How does this SDK answer MapVirtualKey?  entrydrive needs the PC scan code for
// a virtual key so that a chord it posts says which key was pressed, and its
// first attempt got 0x3B (F1's scan) back for 'p'.  Which half was wrong -- the
// call, the header, or the layout -- is what this asks.
#include <stdio.h>
#include <windows.h>

int main( void )
{
    const UINT vks[] = { 'A', 'P', 'S', 'X', '0', VK_F1, VK_LEFT, VK_PRIOR };
    unsigned i;

    printf( "MapVirtualKeyA(vk, 0) and MapVirtualKeyExA(vk, 0, GetKeyboardLayout(0))\n" );
    for( i = 0; i < sizeof( vks ) / sizeof( vks[ 0 ] ); ++i )
        printf( "  vk %02X: map0=%04X  mapex=%04X\n",
                vks[ i ],
                (unsigned) MapVirtualKeyA( vks[ i ], 0 ),
                (unsigned) MapVirtualKeyExA( vks[ i ], 0,
                                             GetKeyboardLayout( 0 ) ) );
    printf( "keyboard layout handle: %p\n", (void *) GetKeyboardLayout( 0 ) );
    return 0;
}
