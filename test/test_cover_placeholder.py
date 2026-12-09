"""Compile the real cover fallback with a recording renderer."""
import pathlib, subprocess, tempfile, unittest
ROOT = pathlib.Path(__file__).resolve().parents[1]
class CoverFallback(unittest.TestCase):
    def test_uniform_background_and_title(self):
        text=(ROOT/'src/components/themes/BaseTheme.cpp').read_text()
        start=text.index('void BaseTheme::drawCoverPlaceholder(')
        end=text.index('\nbool BaseTheme::drawCoverThumbFill',start)
        body=text[start:end].replace('const GfxRenderer& renderer, Rect rect)', 'const GfxRenderer& renderer, Rect rect, const char* title)')
        source=r'''#include <algorithm>
#include <cassert>
#include <string>
#include <vector>
struct Rect { int x,y,width,height; };
constexpr int CoverIcon=0, UI_10_FONT_ID=10;
struct GfxRenderer {
 mutable int fills=0, icons=0, texts=0; mutable bool ink=false;
 void fillRect(int,int,int,int,bool b)const{++fills;ink=b;}
 void drawRect(int,int,int,int,bool)const{}
 void drawIcon(int,int,int,int)const{++icons;}
 int getLineHeight(int)const{return 14;}
 int getTextWidth(int,const char*)const{return 60;}
 std::vector<std::string> wrappedText(int,const char* t,int,int)const{return {t};}
 void drawText(int,int x,int y,const char* t,bool)const{assert(x>=10 && y>=20 && y<200);assert(std::string(t)=="Kiem Lai");++texts;}
};
struct BaseTheme{static void drawCoverPlaceholder(const GfxRenderer&,Rect,const char* = nullptr);};
'''+body+r'''
int main(){GfxRenderer r; BaseTheme::drawCoverPlaceholder(r,{10,20,100,180},"Kiem Lai"); assert(r.fills==1 && !r.ink && r.icons==1 && r.texts==1); GfxRenderer empty; BaseTheme::drawCoverPlaceholder(empty,{0,0,0,0},"Kiem Lai"); assert(!empty.fills);}
'''
        with tempfile.TemporaryDirectory() as d:
            p=pathlib.Path(d);(p/'test.cpp').write_text(source)
            subprocess.run(['c++','-std=c++20',str(p/'test.cpp'),'-o',str(p/'test')],check=True,capture_output=True)
            subprocess.run([str(p/'test')],check=True,capture_output=True)
if __name__=='__main__':unittest.main()
