# XJS Engine
# tests/regexp.py    2026-12-28
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
#
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com


"""Run with the optional libregexp backend linked into the CLI and xjs-rt."""

from semantics import main


CASES = {
    "regexp-replacement-observable": (r"""
        const r=/./g;let n=0,log='';
        r.exec=function(){log+='e';if(n===2)return null;return {length:2,0:'x',1:n,index:2*n++,groups:{name:'N'}};};
        const a='abc'.replace(r,(s,c,i,input,g)=>{log+='r';return c+g.name+i;});
        console.log(a,log);
        n=0;console.log('abc'.replace(r,'$<name>:$1:$&'));
    """, "0N0b1N2 eeerr\nN:0:xbN:1:x"),
    "regexp-species-split": (r"""
        const r=/a/u;let log='';
        r.constructor={[Symbol.species]:function(x,f){log+=(x===r)+':'+f;return /b/y;}};
        console.log('abc'.split(r).join(','),log);
        const x=/x/g;x.lastIndex=1;
        x.constructor={[Symbol.species]:function(a,f){return /b/g;}};
        const it='abb'.matchAll(x);
        console.log(it.next().value.index,it.next().value.index,it.next().done,x.lastIndex);
    """, "a,c true:uy\n1 2 true 1"),
    "regexp-generic": (r"""
        let n=0;
        const r={flags:'gu',lastIndex:8,exec(){if(n++===2)return null;return {0:'',index:3,length:1};}};
        console.log(RegExp.prototype[Symbol.match].call(r,'😀b').length,r.lastIndex);
        r.exec=function(){this.lastIndex=5;return {index:'hit'};};
        console.log(RegExp.prototype[Symbol.search].call(r,'a'),r.lastIndex);
    """, "2 3\nhit 3"),
    "regexp-recompile": (r"""
        const re=/(a)/g;
        const value='aa'.replace(re, (s,x)=>{re.compile('b','i');return x+'!';});
        console.log(value,re.source,re.flags);
        const r=/a/g;
        r.lastIndex={valueOf(){r.compile('b');return 0;}};
        console.log(r.test('a'),r.source,r.lastIndex);
    """, "a!a! b i\nfalse b 0"),
    "regexp-escape": (r"""
        console.log(RegExp.escape("foo-bar+😀"),RegExp.escape("#\n\u1234\ud800"));
        const getter=Object.getOwnPropertyDescriptor(RegExp.prototype,'flags').get;
        console.log(getter.call({global:true,dotAll:1,unicodeSets:true,hasIndices:true}));
    """, r"\x66oo\x2dbar\+😀 \x23\nሴ\ud800" + "\ndgsv"),
    "non-bmp-pattern": (r"""
        const s='😀😀';
        console.log(/😀+/g.exec(s)[0].length,/😀+/gu.exec(s)[0].length,
                    /[😀]/g.exec(s)[0].length,/[😀]/v.exec(s)[0].length);
        console.log(new RegExp('😀','g').test(s),/😀/g.source);
    """, "2 4 1 2\ntrue 😀"),
    "regexp-subclass": (r"""
        class Search extends RegExp {
            [Symbol.replace](s,v) { return 'hit:'+super[Symbol.replace](s,v); }
        }
        const rx=new Search('a','g');
        console.log(rx instanceof Search,rx instanceof RegExp,'aba'.replaceAll(rx,'x'));
        RegExp.prototype[Symbol.match]=function(s){return this.source+'@'+s;};
        console.log('aba'.match('ab'));
    """, "true true hit:xbx\nab@aba"),
    "indices": (r"""
        const r=/(?<face>😀)(.)/dgu;
        const m=r.exec('中😀好🙂');
        console.log(r.flags,r.source,r.hasIndices,r.lastIndex,m.index,m.input);
        console.log(m[1],m[2],m.groups.face,JSON.stringify(m.indices));
        console.log(m.indices.groups.face===m.indices[1]);
        console.log(Object.keys(m).join(),Object.keys(m.indices).join());
    """, "dgu (?<face>😀)(.) true 4 1 中😀好🙂\n😀 好 😀 [[1,4],[1,3],[3,4]]\ntrue\n"
         "0,1,2,index,input,groups,indices 0,1,2,groups"),
    "bounded-character-repeat": (r"""
        const face='😀', text='a'.repeat(4095)+face+'a'.repeat(4101);
        const full=/^[a😀]+$/dgu;
        const m=full.exec(text);
        console.log(m[0].length,m.indices[0].join(),full.lastIndex,full.test(text),full.lastIndex);
        console.log(/^\p{ASCII}+$/u.test(text),/^.+$/u.test(text),/^[a😀]+$/u.test(text+'x'));
        console.log(/^a+$/m.test('b\n'+'a'.repeat(9000)),/^(a|😀)+$/u.test(text));
    """, "8198 0,8198 8198 false 0\nfalse true false\ntrue true"),
    "optional-capture": (r"""
        const m=/(a)(?<c>c)?(?<a>d)(?<b>e)/d.exec("xade");
        console.log(m.groups.a,m.groups.c,JSON.stringify(m.indices));
        console.log(m.indices.groups.c,Object.keys(m.groups).join());
        const p=/x/.exec('x');
        console.log(Object.hasOwn(p,'groups'),Object.hasOwn(p,'indices'),p.groups);
    """, "d undefined [[1,4],[1,2],null,[2,3],[3,4]]\nundefined c,a,b\ntrue false undefined"),
    "units": (r"""
        const r=/./dg;
        const s='😀';
        for (let i=0;i<2;i++) {
            const m=r.exec(s);
            console.log(m[0].charCodeAt(0),m.index,m.indices[0].join(),r.lastIndex);
        }
        console.log(/^.$/u.test(s),/^.$/.test(s),/[a-z]/.exec('😃a').index);
    """, "55357 0 0,1 1\n56832 1 1,2 2\ntrue false 2"),
    "sticky": (r"""
        const r=/a/dy;
        r.lastIndex=1;
        console.log(r.exec("😀abc"),r.lastIndex);
        r.lastIndex=2;
        const m=r.exec("😀abc");
        console.log(m.index,m.indices[0].join(),r.lastIndex);
        r.lastIndex=2;
        console.log('😀abc'.replace(r,'!'),r.lastIndex);
        console.log('😀abc'.replace(r,'!'),r.lastIndex);
    """, "null 0\n2 2,3 3\n😀!bc 3\n😀abc 0"),
    "construct": (r"""
        const r=new RegExp('(?<k>b)','idg');
        const m=r.exec('aBc');
        console.log(r.flags,m[1],m.groups.k,m.indices.groups.k.join(),r.lastIndex,r.exec('aBc'),r.lastIndex);
        const t=new RegExp(r);
        console.log(r===RegExp(r),r===t,t.flags,t.source,t.constructor===RegExp,t instanceof RegExp);
        console.log(new RegExp('').toString(),new RegExp("a/b").toString());
    """, "dgi B B 1,2 2 null 0\ntrue false dgi (?<k>b) true true\n/(?:)/ /a\\/b/"),
    "last-index": (r"""
        const r=/a/g;
        r.lastIndex=-2;
        console.log(r.test('a'),r.lastIndex);
        r.lastIndex=99;
        console.log(r.test('a'),r.lastIndex);
        for(const re of [/a/,/a/g,/a/y]){
            Object.defineProperty(re,'lastIndex',{writable:false});
            try{console.log(re.test('a'))}catch(e){console.log(e.name)}
        }
    """, "true 1\nfalse 0\ntrue\nTypeError\nTypeError"),
    "bad-pattern": (r"""
        for(const [pattern,flags] of [['a','xx'],['a','uu'],['[','u'],['(','d'],['a','vu']]){
            try{ new RegExp(pattern,flags); }catch(e){ console.log(e.name); }
        }
    """, "SyntaxError\nSyntaxError\nSyntaxError\nSyntaxError\nSyntaxError"),
    "bad-literal": (r"const a=/[b-a]/;", None),
    "bad-flags": (r"const a=/x/gg;", None),
    "large-captures": (r"""
        const re=new RegExp('(.)'.repeat(45),'d');
        const s='x'.repeat(45);
        const a=re.exec(s);
        console.log(a.length,a.indices.length,a.indices[45].join());
        console.log(s.replace(re,(...args)=>args.length+':'+args[46]));
    """, "46 46 44,45\n48:0"),
    "replace": (r"""
        const s='a😀bc', re=/(?<c>b)(c)/du;
        console.log(s.replace(re,'$<c>/$2'));
        console.log(s.replace(re,(m,b,c,i,t,g)=>i+':'+g.c+':'+t));
        console.log('中😀x文y'.replace(/[xy]/g,(s,i)=>i));
        console.log('年12月03'.replace(/(\d)(\d)/g,'$2$1'));
    """, "a😀b/c\na😀3:b:a😀bc\n中😀3文5\n年21月30"),
    "replace-tokens": (r"""
        console.log("a中z".replace(/(?<a>中)(x)?/,"[$$][$&][$1][$2][$01][$12][$<a>][$<absent>]"));
        console.log('a😀b'.replace(/😀/u,"[$`][$']"));
        console.log('xy'.replaceAll(/(?:)/g,'_'));
    """, "a[$][中][中][][中][中2][中][]z\na[a][b]b\n_x_y_"),
    "empty-advance": (r"""
        console.log('😀a'.replace(/(?:)/gu,'-'));
        console.log('😀x👏'.split(/(?:)/u).join('-'));
        console.log(JSON.stringify('😀'.split(/(?:)/)));
        console.log('😀a'.match(/(?:)/gu).length);
        console.log([...'😀a'.matchAll(/(?:)/gu)].map(m=>m.index).join());
    """, "-😀-a-\n😀-x-👏\n[\"\\ud83d\",\"\\ude00\"]\n3\n0,2,3"),
    "split": (r"""
        const r=/(x)|(y)/gu;
        r.lastIndex=7;
        console.log(JSON.stringify('😀x👏y'.split(r)),r.lastIndex);
        console.log(JSON.stringify('😀x👏y'.split(r,3)));
        console.log(JSON.stringify(''.split(/(?:)/)),JSON.stringify(''.split(/x/)));
        console.log('abcxdef'.split(/x/y).join(':'));
    """, "[\"😀\",\"x\",null,\"👏\",null,\"y\",\"\"] 7\n[\"😀\",\"x\",null]\n[] [\"\"]\nabc:def"),
    "match-all": (r"""
        const r=/./dgu;
        r.lastIndex=2;
        const it='😀x👏'.matchAll(r);
        console.log(it[Symbol.iterator]()===it,it.next().value.index,it.next().value.index,it.next().done,r.lastIndex);
        console.log('😀x👏'.search(/x/g),'😀x👏'.match(/./gu).join('-'));
        console.log('😀x'.match(/x/du).indices[0].join());
        for(const fn of [()=>''.matchAll(/a/),()=>''.replaceAll(/a/,'x')]){
            try{ fn(); }catch(e){ console.log(e.name); }
        }
    """, "true 2 3 true 2\n2 😀-x-👏\n2,3\nTypeError\nTypeError"),
    "search-last-index": ("""
        const r=/x/g;
        r.lastIndex=7;
        console.log('😀x👏'.search(r),r.lastIndex);
        Object.defineProperty(r,'lastIndex',{value:0,writable:false});
        try{console.log('abcx'.search(r));}catch(e){console.log(e.name);}
        const it='ab'.matchAll(/./g);
        console.log(Reflect.ownKeys(it).length,Object.hasOwn(it,'next'));
    """, "2 7\nTypeError\n0 false"),
    "index-conversion": ("""
        let n=0;
        for(const r of [/a/,/a/g,/a/y]){
            r.lastIndex={valueOf(){n++;return 1;}};
            console.log(r.exec('aa').index,n);
            r.lastIndex=1n;
            try{console.log(r.test('aa'));}catch(e){console.log(e.name);}
        }
        const re=/./g;re.lastIndex={valueOf(){n++;return 1;}};
        const it='abc'.matchAll(re);
        console.log(n,it.next().value.index,n);
    """, "0 1\nTypeError\n1 2\nTypeError\n1 3\nTypeError\n4 1 4"),
    "regexp-primitive": ("""
        const o={[Symbol.toPrimitive](hint){console.log(hint);return hint==='number'?1:'b';}};
        const r=new RegExp(o,'gy');r.lastIndex=o;
        console.log(r.source,r.test('ab'),r.lastIndex);
        console.log(String(RegExp.prototype),String(/x/i),RegExp.prototype.toString.call({source:'z',flags:'y'}));
        r.lastIndex={valueOf(){throw 8;}};
        try{r.exec('b');}catch(e){console.log(e);}
    """, "string\nnumber\nb true 2\n/(?:)/ /x/i /z/y\n8"),
    "regexp-symbols": ("""
        const r=/x/g;
        console.log(r[Symbol.match]('xx').join(),r[Symbol.replace]('xx','q'),r[Symbol.search]('aax'),
                    r[Symbol.split]('xx').length,[...r[Symbol.matchAll]('xx')].length);
        console.log([.../x/[Symbol.matchAll]('xx')].length);
        r[Symbol.replace]=function(s,v){return this.source+':'+s+':'+v;};
        console.log('ba'.replace(r,5),'xa'.replaceAll(r,'t'));
        r[Symbol.match]=false;console.log('/x/g'.includes(r));
    """, "x,x qq 2 3 2\n1\nx:ba:5 x:xa:t\ntrue"),
    "custom-exec": ("""
        const x=/a/;
        x.exec=function(s){console.log(s);return null;};
        console.log(x.test('a'),'a'.match(x)===null);
        x.exec=()=>4;try{x.test('a');}catch(e){console.log(e.name);}
        const r=/x/g;r.lastIndex=2;
        r.exec=function(s){console.log('start',this.lastIndex,s);this.lastIndex=12;return {0:'a',index:6};};
        console.log('xxx'.search(r),r.lastIndex);
    """, "a\na\nfalse true\nTypeError\nstart 0 xxx\n6 2"),
    "custom-exec-global": ("""
        const re=/./g, orig=re.exec;re.lastIndex=5;
        re.exec=function(s){const x=orig.call(this,s);return x&&[x[0]+'!'];};
        console.log('abc'.match(re).join(),re.lastIndex);
        const r=/(?:)/gu,f=r.exec;
        r.exec=function(s){return f.call(this,s);};
        console.log('😀'.match(r).length,r.lastIndex);
    """, "a!,b!,c! 0\n2 0"),
    "nested-callback": (r"""
        const r=/(?<x>x)/g;
        console.log("xx".replace(r,(value,x,i,s,g)=>{
            r.lastIndex=0;
            const nested=r.exec('x');
            return g.x+i+nested.index;
        }),r.lastIndex);
        try { 'a'.replace(/a/g,()=>{throw 'bad';}); }catch(e){console.log(e);}
    """, "x00x10 1\nbad"),
}


if __name__ == "__main__":
    raise SystemExit(main(CASES, {}, __doc__))
