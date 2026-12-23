using System;
using System.Collections.Generic;
using Game;
using XBufferNet;

// Views taken when their element was made and kept while the buffer changes:
// each reads its element wherever it is by now, and ends with it.
internal sealed class Held {
    readonly Track<Hero> heroes = new Track<Hero>(h => { var f = Fnv.New(); return f.U(h.id).U(h.bag.Count).S(h.name.Utf8).Hash; });
    readonly Track<XString> lines = new Track<XString>(s => { var f = Fnv.New(); return f.S(s.Utf8).Hash; });
    readonly Track<XVector<int>> grid = new Track<XVector<int>>(row => { var f = Fnv.New(); return f.U(row.Count).U(row.Count == 0 ? 0 : row[0]).Hash; });

    // After the edit `op` with the place `i` (Ops.Apply).
    internal void Edited(Kitchen k, int op, int i, int v, Random r) {
        heroes.Follow(k.heroes, op == 43 || op == 44 || op == 45 ? i : -1, op == 70 && v % 16 == 2);
        lines.Follow(k.lines, op == 34 || op == 35 ? i : -1, op == 70 && v % 16 == 1);
        grid.Follow(k.grid, op == 40 ? i : -1, op == 70 && v % 16 == 8);
        heroes.Check(k.heroes, r);
        lines.Check(k.lines, r);
        grid.Check(k.grid, r);
    }
    // After another message: every view has ended.
    internal void Replaced(Kitchen k) {
        heroes.Replaced(k.heroes);
        lines.Replaced(k.lines);
        grid.Replaced(k.grid);
    }

    sealed class Track<V> where V : struct, IXView<V> {
        readonly Func<V, ulong> content;
        readonly List<V> views = new List<V>();
        V ended;            // one whose element is gone
        bool any;
        internal Track(Func<V, ulong> content) => this.content = content;

        // `place`: of an insertion or removal, before it is taken modulo the places there were; -1: at the end.
        internal void Follow(XVectorOf<V> list, int place, bool cleared) {
            if (cleared) {
                if (views.Count != 0) End(views[views.Count - 1]);
                views.Clear();
            } else if (list.Count > views.Count) {
                int at = place < 0 ? views.Count : place % (views.Count + 1);
                views.Insert(at, list[at]);
            } else if (list.Count < views.Count) {
                int at = place % views.Count;
                End(views[at]);
                views.RemoveAt(at);
            }
            Test.Require(list.Count == views.Count, "the number of elements");
        }
        void End(V view) {
            ended = view;
            any = true;
        }

        internal void Check(XVectorOf<V> list, Random r) {
            if (views.Count != 0) Same(list, r.Next(views.Count));
            if (any) Gone(ended);
        }
        void Same(XVectorOf<V> list, int at) =>
            Test.Require(content(views[at]) == content(list[at]), "a view kept of " + typeof(V).Name + " " + at + " reads something else");
        void Gone(V view) {
            try {
                content(view);
            } catch (InvalidOperationException) {
                return;
            }
            Test.Require(false, "a view of a removed " + typeof(V).Name + " still reads");
        }

        internal void Replaced(XVectorOf<V> list) {
            foreach (V view in views) Gone(view);
            views.Clear();
            for (int i = 0; i < list.Count; ++i) views.Add(list[i]);
        }
    }
}
