// glb2collide.cs — VRF-Physik-GLB → 2.5D-Kollisionsraster (.bin) für OwOEsp.
// Rasterisiert alle Dreiecke in Zellen (cellSize, Default 64u):
//   • flache Flächen (|nz| groß): Boden-Layer (max 8, dedupliziert) → Landepunkte
//   • steile Flächen (Wände): z-Intervalle (max 2, gemerged) → Flug-Blocker
// Koordinaten: glTF (Y-up) → Source2 (x, -z, y) [axismap=b: (x, +z, y)].
// Usage: dotnet run glb2collide.cs -- <in.glb> <out.bin> [cell=64] [axismap=a|b] [dump=none|stats]
using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text.Json;

internal sealed class BufView { public int Buffer, Offset, Length, Stride; }
internal sealed class Acc { public int View, Offset, Count, Comp, Type; public float[] Min = new float[3], Max = new float[3]; }

internal static class Prog
{
    private static void Fail(string msg) { Console.Error.WriteLine(msg); Environment.Exit(2); }

    private static int Main(string[] args)
    {
        if (args.Length < 2) { Console.Error.WriteLine("usage: glb2collide <in.glb> <out.bin> [cell=64] [a|b]"); return 2; }
        string inPath = args[0], outPath = args[1];
        float cell = args.Length > 2 ? float.Parse(args[2], CultureInfo.InvariantCulture) : 64f;

        byte[] raw = File.ReadAllBytes(inPath);
        if (raw.Length < 20 || BinaryPrimitives.ReadUInt32LittleEndian(raw) != 0x46546C67) Fail("kein GLB");
        byte[]? json = null, bin = null;
        int off = 12;
        while (off + 8 <= raw.Length)
        {
            int len = BinaryPrimitives.ReadInt32LittleEndian(raw.AsSpan(off));
            uint type = BinaryPrimitives.ReadUInt32LittleEndian(raw.AsSpan(off + 4));
            if (type == 0x4E4F534A) json = raw.AsSpan(off + 8, len).ToArray();
            else if (type == 0x004E4942) bin = raw.AsSpan(off + 8, len).ToArray();
            off += 8 + len;
        }
        if (json == null || bin == null) Fail("Chunks fehlen");

        var doc = JsonDocument.Parse(json);
        var root = doc.RootElement;

        var views = new List<BufView>();
        foreach (var v in root.GetProperty("bufferViews").EnumerateArray())
            views.Add(new BufView
            {
                Buffer = v.GetProperty("buffer").GetInt32(),
                Offset = v.TryGetProperty("byteOffset", out var bo) ? bo.GetInt32() : 0,
                Length = v.GetProperty("byteLength").GetInt32(),
                Stride = v.TryGetProperty("byteStride", out var bs) ? bs.GetInt32() : 0,
            });

        var accs = new List<Acc>();
        foreach (var a in root.GetProperty("accessors").EnumerateArray())
        {
            var acc = new Acc
            {
                View = a.TryGetProperty("bufferView", out var bv) ? bv.GetInt32() : -1,
                Offset = a.TryGetProperty("byteOffset", out var ao) ? ao.GetInt32() : 0,
                Count = a.GetProperty("count").GetInt32(),
                Comp = a.GetProperty("componentType").GetInt32(),
                Type = a.GetProperty("type").GetString() == "VEC3" ? 3 : 1,
            };
            if (a.TryGetProperty("min", out var mn)) for (int k = 0; k < 3 && k < mn.GetArrayLength(); k++) acc.Min[k] = mn[k].GetSingle();
            if (a.TryGetProperty("max", out var mx)) for (int k = 0; k < 3 && k < mx.GetArrayLength(); k++) acc.Max[k] = mx[k].GetSingle();
            accs.Add(acc);
        }

        // ── Node-Weltmatrizen (column-major) ─────────────────────────────────
        var nodes = root.GetProperty("nodes");
        int nNodes = nodes.GetArrayLength();
        var world = new float[nNodes][];
        float[] Identity() => new float[] { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        var scene = root.GetProperty("scenes")[root.TryGetProperty("scene", out var sc) ? sc.GetInt32() : 0];
        var stack = new Stack<(int idx, float[] m)>();
        foreach (var n in scene.GetProperty("nodes").EnumerateArray()) stack.Push((n.GetInt32(), Identity()));
        while (stack.Count > 0)
        {
            var (idx, pm) = stack.Pop();
            var node = nodes[idx];
            float[] local;
            if (node.TryGetProperty("matrix", out var mm))
            {
                local = new float[16];
                int k = 0;
                foreach (var f in mm.EnumerateArray()) local[k++] = f.GetSingle();
            }
            else
            {
                float tx = 0, ty = 0, tz = 0, qx = 0, qy = 0, qz = 0, qw = 1, sx = 1, sy = 1, sz = 1;
                if (node.TryGetProperty("translation", out var tr)) { tx = tr[0].GetSingle(); ty = tr[1].GetSingle(); tz = tr[2].GetSingle(); }
                if (node.TryGetProperty("rotation", out var ro)) { qx = ro[0].GetSingle(); qy = ro[1].GetSingle(); qz = ro[2].GetSingle(); qw = ro[3].GetSingle(); }
                if (node.TryGetProperty("scale", out var scl)) { sx = scl[0].GetSingle(); sy = scl[1].GetSingle(); sz = scl[2].GetSingle(); }
                float x2 = qx + qx, y2 = qy + qy, z2 = qz + qz;
                float xx = qx * x2, xy = qx * y2, xz = qx * z2, yy = qy * y2, yz = qy * z2, zz = qz * z2;
                float wx = qw * x2, wy = qw * y2, wz = qw * z2;
                local = new float[16];
                local[0] = (1 - (yy + zz)) * sx; local[1] = (xy + wz) * sx; local[2] = (xz - wy) * sx; local[3] = 0;
                local[4] = (xy - wz) * sy; local[5] = (1 - (xx + zz)) * sy; local[6] = (yz + wx) * sy; local[7] = 0;
                local[8] = (xz + wy) * sz; local[9] = (yz - wx) * sz; local[10] = (1 - (xx + yy)) * sz; local[11] = 0;
                local[12] = tx; local[13] = ty; local[14] = tz; local[15] = 1;
            }
            world[idx] = Mul(pm, local);
            if (node.TryGetProperty("children", out var ch))
                foreach (var c in ch.EnumerateArray()) stack.Push((c.GetInt32(), world[idx]));
        }
        // raw-Modus: Matrizen ignorieren (Rohdaten = Source-Einheiten)
        if (args.Length > 3 && args[3].Trim().ToLowerInvariant() == "raw")
            for (int i = 0; i < nNodes; i++) world[i] = Identity();

        float[] Mul(float[] a, float[] b)
        {
            var c = new float[16];
            for (int col = 0; col < 4; col++)
                for (int row = 0; row < 4; row++)
                {
                    float s = 0;
                    for (int k = 0; k < 4; k++) s += a[k * 4 + row] * b[col * 4 + k];
                    c[col * 4 + row] = s;
                }
            return c;
        }

        // glTF → Source2:  VRF-Matrix liefert Meter in permutierter Achsenfolge
        // (a,b,c) = 0.0254·(y_src, z_src, x_src).  Rückabbildung: (gx,gz,gy)/0.0254.
        // Modus "raw": Rohdaten direkt als Source-Einheiten (Matrizen ignoriert).
        const float MeterScale = 0.0254f;
        bool rawMode = args.Length > 3 && args[3].Trim().ToLowerInvariant() == "raw";
        void ToSrc(float gx, float gy, float gz, out float sx, out float sy, out float sz)
        {
            if (rawMode) { sx = gx; sy = gy; sz = gz; }
            else { sx = gz / MeterScale; sy = gx / MeterScale; sz = gy / MeterScale; }
        }
        void XForm(float[] m, float x, float y, float z, out float ox, out float oy, out float oz)
        {
            ox = m[0] * x + m[4] * y + m[8] * z + m[12];
            oy = m[1] * x + m[5] * y + m[9] * z + m[13];
            oz = m[2] * x + m[6] * y + m[10] * z + m[14];
        }

        var meshes = root.GetProperty("meshes");

        // ── Pass 1: Bounds (aus Accessor-Min/Max-Ecken × Weltmatrix) ─────────
        float mnx = float.MaxValue, mny = float.MaxValue, mxx = float.MinValue, mxy = float.MinValue;
        long triTotal = 0;
        foreach (int ni in NodeMeshes())
        {
            var node = nodes[ni];
            if (!node.TryGetProperty("mesh", out var mi)) continue;
            var mesh = meshes[mi.GetInt32()];
            foreach (var pr in mesh.GetProperty("primitives").EnumerateArray())
            {
                var pa = accs[pr.GetProperty("attributes").GetProperty("POSITION").GetInt32()];
                float[] m = world[ni];
                for (int c = 0; c < 8; c++)
                {
                    float x = (c & 1) == 0 ? pa.Min[0] : pa.Max[0];
                    float y = (c & 2) == 0 ? pa.Min[1] : pa.Max[1];
                    float z = (c & 4) == 0 ? pa.Min[2] : pa.Max[2];
                    XForm(m, x, y, z, out float gx, out float gy, out float gz);
                    ToSrc(gx, gy, gz, out float sx, out float sy, out _);
                    if (sx < mnx) mnx = sx; if (sx > mxx) mxx = sx;
                    if (sy < mny) mny = sy; if (sy > mxy) mxy = sy;
                }
                var ia = accs[pr.GetProperty("indices").GetInt32()];
                triTotal += ia.Count / 3;
            }
        }
        if (triTotal == 0) Fail("keine Dreiecke");

        float pad = cell * 2f;
        float orgX = MathF.Floor((mnx - pad) / cell) * cell;
        float orgY = MathF.Floor((mny - pad) / cell) * cell;
        int nx = (int)MathF.Ceiling((mxx + pad - orgX) / cell) + 1;
        int ny = (int)MathF.Ceiling((mxy + pad - orgY) / cell) + 1;
        int nCells = nx * ny;
        Console.WriteLine($"Quelle: {triTotal:N0} Dreiecke, Bounds x[{mnx:F0}..{mxx:F0}] y[{mny:F0}..{mxy:F0}], Raster {nx}x{ny} @ {cell}u");

        var nf = new byte[nCells];
        var nw = new byte[nCells];
        var fl = new short[nCells * 8];
        var wl = new short[nCells * 4];
        var wmask = new byte[nCells]; // 4x4 Unterzellen-Bits (16u) je Zelle
        // MaxFl 8: große Ebenen (Vertigo-City z~ -992/9360, Skybox-Planes) belegen
        // sonst alle 3 Slots und verdrängen die echten begehbaren Böden.
        const int MaxFl = 8, MaxWl = 2;
        float sub = cell / 4f;        // Unterzellen-Kante (16u bei cell=64)
        if ((int)cell != 64) Fail("Unterzellen-Maske braucht cell=64");

        void FloorAdd(int ci, float z)
        {
            // Nur Sicherheitsnetz - reale Map-Geometrie liegt immer weit innerhalb.
            // Vertigo z.B. baut bei z ~11000-14500 (Tower auf Skyline!).
            if (z > 20000f || z < -20000f) return;
            int b = ci * 8;
            int n = nf[ci];
            for (int k = 0; k < n; k++) if (MathF.Abs(fl[b + k] - z) <= 2.5f) { return; }
            if (n >= MaxFl) return;
            fl[b + n] = (short)MathF.Round(z);
            // absteigend sortiert halten (höchste zuerst)
            for (int k = n; k > 0 && fl[b + k] > fl[b + k - 1]; k--) { (fl[b + k], fl[b + k - 1]) = (fl[b + k - 1], fl[b + k]); }
            nf[ci] = (byte)(n + 1);
        }
        void WallAdd(int ci, float z0, float z1)
        {
            if (z1 < -20000f || z0 > 20000f) return;
            if (z0 < -20000f) z0 = -20000f;
            if (z1 > 20000f) z1 = 20000f;
            if (z1 - z0 < 2f) return;
            int b = ci * 4;
            int n = nw[ci];
            for (int k = 0; k < n; k++)
            {
                float a0 = wl[b + k * 2], a1 = wl[b + k * 2 + 1];
                if (z0 <= a1 + 6f && z1 >= a0 - 6f) // überlappend/nah → mergen
                {
                    wl[b + k * 2] = (short)MathF.Round(MathF.Min(a0, z0));
                    wl[b + k * 2 + 1] = (short)MathF.Round(MathF.Max(a1, z1));
                    return;
                }
            }
            if (n >= MaxWl) return;
            wl[b + n * 2] = (short)MathF.Round(z0);
            wl[b + n * 2 + 1] = (short)MathF.Round(z1);
            nw[ci] = (byte)(n + 1);
        }

        // ── Pass 2: Rastern ─────────────────────────────────────────────────
        byte[] binData = bin;

        foreach (int ni in NodeMeshes())
        {
            var node = nodes[ni];
            if (!node.TryGetProperty("mesh", out var mi)) continue;
            var mesh = meshes[mi.GetInt32()];
            float[] m = world[ni];
            foreach (var pr in mesh.GetProperty("primitives").EnumerateArray())
            {
                if (pr.TryGetProperty("mode", out var mode) && mode.GetInt32() != 4) continue;
                var ia = accs[pr.GetProperty("indices").GetInt32()];
                var pa = accs[pr.GetProperty("attributes").GetProperty("POSITION").GetInt32()];
                var iv = views[ia.View];
                var pv = views[pa.View];
                int isz = ia.Comp == 5125 ? 4 : ia.Comp == 5123 ? 2 : 1;
                int pstride = pv.Stride > 0 ? pv.Stride : 12;

                // Komponente c (0=x, 1=y, 2=z) von Vertex idx lesen.
                // (Fruehere Version multiplizierte idx mit dem Vertex-Stride und
                //  las damit die X-Komponenten von Nachbar-Vertices -> falsches Z!)
                float PX(int idx, int c)
                {
                    long o = pv.Offset + (long)pa.Offset + (long)idx * pstride + c * 4;
                    return BinaryPrimitives.ReadSingleLittleEndian(binData.AsSpan((int)o, 4));
                }
                uint IX(int i)
                {
                    long o = iv.Offset + (long)ia.Offset + (long)i * isz;
                    return isz switch
                    {
                        1 => binData[(int)o],
                        2 => BinaryPrimitives.ReadUInt16LittleEndian(binData.AsSpan((int)o, 2)),
                        _ => BinaryPrimitives.ReadUInt32LittleEndian(binData.AsSpan((int)o, 4)),
                    };
                }

                int nTris = ia.Count / 3;
                for (int t = 0; t < nTris; t++)
                {
                    uint i0 = IX(t * 3), i1 = IX(t * 3 + 1), i2 = IX(t * 3 + 2);
                    XForm(m, PX((int)i0, 0), PX((int)i0, 1), PX((int)i0, 2), out float g0x, out float g0y, out float g0z);
                    XForm(m, PX((int)i1, 0), PX((int)i1, 1), PX((int)i1, 2), out float g1x, out float g1y, out float g1z);
                    XForm(m, PX((int)i2, 0), PX((int)i2, 1), PX((int)i2, 2), out float g2x, out float g2y, out float g2z);
                    ToSrc(g0x, g0y, g0z, out float a0x, out float a0y, out float a0z);
                    ToSrc(g1x, g1y, g1z, out float a1x, out float a1y, out float a1z);
                    ToSrc(g2x, g2y, g2z, out float a2x, out float a2y, out float a2z);

                    // Normale (2D-Kreuzprodukt-Z = nz ohne Normierung via 3D)
                    float e1x = a1x - a0x, e1y = a1y - a0y, e1z = a1z - a0z;
                    float e2x = a2x - a0x, e2y = a2y - a0y, e2z = a2z - a0z;
                    float cx = e1y * e2z - e1z * e2y;
                    float cy = e1z * e2x - e1x * e2z;
                    float cz = e1x * e2y - e1y * e2x;
                    float lenN = MathF.Sqrt(cx * cx + cy * cy + cz * cz);
                    if (lenN < 1e-6f) continue;
                    float nz = MathF.Abs(cz) / lenN;

                    float tminx = MathF.Min(a0x, MathF.Min(a1x, a2x));
                    float tmaxx = MathF.Max(a0x, MathF.Max(a1x, a2x));
                    float tminy = MathF.Min(a0y, MathF.Min(a1y, a2y));
                    float tmaxy = MathF.Max(a0y, MathF.Max(a1y, a2y));
                    int c0 = (int)MathF.Floor((tminx - orgX) / cell), c1 = (int)MathF.Floor((tmaxx - orgX) / cell);
                    int r0 = (int)MathF.Floor((tminy - orgY) / cell), r1 = (int)MathF.Floor((tmaxy - orgY) / cell);
                    if (c0 < 0) c0 = 0; if (r0 < 0) r0 = 0;
                    if (c1 >= nx) c1 = nx - 1; if (r1 >= ny) r1 = ny - 1;
                    if (c0 > c1 || r0 > r1) continue;

                    bool isFloor = nz >= 0.35f;
                    float zmin = MathF.Min(a0z, MathF.Min(a1z, a2z));
                    float zmax = MathF.Max(a0z, MathF.Max(a1z, a2z));

                    // 2D-Baryzentrik-Denominator
                    float denom = (a1y - a2y) * (a0x - a2x) + (a2x - a1x) * (a0y - a2y);
                    float invDen = MathF.Abs(denom) > 1e-9f ? 1f / denom : 0f;

                    if (isFloor)
                    {
                        for (int r = r0; r <= r1; r++)
                        {
                            float py = orgY + (r + 0.5f) * cell;
                            for (int c = c0; c <= c1; c++)
                            {
                                if (invDen == 0f) continue; // kippt nichts: Floors sind nie 2D-degeneriert hier
                                float px = orgX + (c + 0.5f) * cell;
                                float u = ((a1y - a2y) * (px - a2x) + (a2x - a1x) * (py - a2y)) * invDen;
                                float v = ((a2y - a0y) * (px - a2x) + (a0x - a2x) * (py - a2y)) * invDen;
                                if (u < -0.02f || v < -0.02f || u + v > 1.02f) continue;
                                float z = u * a0z + v * a1z + (1f - u - v) * a2z;
                                FloorAdd(r * nx + c, z);
                            }
                        }
                    }
                    else
                    {
                        // Wände: 16u-Unterzellen (4x4-Bitmaske je Zelle) + z-Intervall.
                        // Die Unterzellen-Maske verkleinert die Phantomzone einer Wand
                        // von +-32u (Zellzentrum) auf +-8u.
                        int sc0 = (int)MathF.Floor((tminx - orgX) / sub) - 1, sc1 = (int)MathF.Floor((tmaxx - orgX) / sub) + 1;
                        int sr0 = (int)MathF.Floor((tminy - orgY) / sub) - 1, sr1 = (int)MathF.Floor((tmaxy - orgY) / sub) + 1;
                        if (sc0 < 0) sc0 = 0; if (sr0 < 0) sr0 = 0;
                        if (sc1 >= nx * 4) sc1 = nx * 4 - 1; if (sr1 >= ny * 4) sr1 = ny * 4 - 1;
                        for (int syr = sr0; syr <= sr1; syr++)
                        {
                            float py = orgY + (syr + 0.5f) * sub;
                            for (int sxc = sc0; sxc <= sc1; sxc++)
                            {
                                float px = orgX + (sxc + 0.5f) * sub;
                                bool inside;
                                if (invDen == 0f)
                                    inside = (px >= tminx - sub && px <= tmaxx + sub && py >= tminy - sub && py <= tmaxy + sub);
                                else
                                {
                                    float u = ((a1y - a2y) * (px - a2x) + (a2x - a1x) * (py - a2y)) * invDen;
                                    float v = ((a2y - a0y) * (px - a2x) + (a0x - a2x) * (py - a2y)) * invDen;
                                    inside = !(u < -0.02f || v < -0.02f || u + v > 1.02f);
                                }
                                if (!inside) continue;
                                int cc = sxc >> 2, rr = syr >> 2;
                                int ci = rr * nx + cc;
                                wmask[ci] |= (byte)(1 << (((syr & 3) << 2) | (sxc & 3)));
                                WallAdd(ci, zmin, zmax);
                            }
                        }
                    }
                }
            }
        }

        // ── Schreiben ───────────────────────────────────────────────────────
        int cellsWithFloor = 0, floorsSum = 0, wallsSum = 0;
        for (int i = 0; i < nCells; i++) { if (nf[i] > 0) cellsWithFloor++; floorsSum += nf[i]; wallsSum += nw[i]; }

        using (var w = new BinaryWriter(File.Create(outPath)))
        {
            w.Write(new byte[] { (byte)'O', (byte)'W', (byte)'C', (byte)'L' });
            w.Write((ushort)2);   // v2: Wand-Unterzellen-Maske
            w.Write((ushort)cell);
            w.Write((ushort)nx);
            w.Write((ushort)ny);
            w.Write((ushort)0);
            w.Write(orgX);
            w.Write(orgY);
            w.Write((uint)floorsSum);
            w.Write((uint)wallsSum);
            var counts = new byte[nCells];
            for (int i = 0; i < nCells; i++) counts[i] = (byte)((nf[i] << 4) | (nw[i] & 0x0F));
            w.Write(counts);
            for (int i = 0; i < nCells; i++)
            {
                int b = i * 8;
                w.Write(nf[i]);
                for (int k = 0; k < nf[i]; k++) w.Write(fl[b + k]);
                w.Write(nw[i]);
                if (nw[i] > 0)
                {
                    w.Write(wmask[i]);
                    int b2 = i * 4;
                    for (int k = 0; k < nw[i]; k++) { w.Write(wl[b2 + k * 2]); w.Write(wl[b2 + k * 2 + 1]); }
                }
            }
        }
        var fi = new FileInfo(outPath);
        Console.WriteLine($"Geschrieben: {outPath} ({fi.Length / 1024.0:F0} KB)  Zellen mit Boden: {cellsWithFloor}/{nCells} ({100.0 * cellsWithFloor / nCells:F1}%), Layer {floorsSum}, Wand-Intervalle {wallsSum}");
        return 0;

        // Hilfsiterator über alle Nodes mit Mesh (auch ohne Szenen-Root)
        IEnumerable<int> NodeMeshes()
        {
            for (int i = 0; i < nNodes; i++)
                if (nodes[i].TryGetProperty("mesh", out _)) yield return i;
        }
    }
}
