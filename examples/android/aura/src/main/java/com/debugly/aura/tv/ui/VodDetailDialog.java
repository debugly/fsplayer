package com.debugly.aura.tv.ui;

import android.app.Dialog;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Bundle;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import androidx.annotation.NonNull;
import androidx.recyclerview.widget.GridLayoutManager;
import androidx.recyclerview.widget.RecyclerView;

import com.debugly.aura.tv.model.TVBoxModels.PlayEpisode;
import com.debugly.aura.tv.model.TVBoxModels.PlaySource;
import com.debugly.aura.tv.model.TVBoxModels.Site;
import com.debugly.aura.tv.model.TVBoxModels.VodItem;
import com.debugly.aura.tv.source.TVBoxSourceManager;

import java.util.ArrayList;
import java.util.List;

/**
 * Android TV Episode & Play Line Detail Dialog (1:1 port of macOS MRSourceHubDetailViewController).
 */
public class VodDetailDialog extends Dialog {

    public interface OnPlayEpisodeListener {
        void onPlayEpisode(VodItem vodItem, PlaySource playSource, int episodeIndex);
    }

    private VodItem mVodItem;
    private final Site mSite;
    private final OnPlayEpisodeListener mPlayListener;
    private int mSelectedSourceIndex = 0;

    private ImageView mPosterView;
    private TextView mTitleLabel;
    private TextView mMetaLabel;
    private TextView mDirectorLabel;
    private TextView mCastLabel;
    private TextView mSynopsisLabel;
    private TextView mPlayFirstBtn;
    private LinearLayout mSourceTabContainer;
    private RecyclerView mEpisodeGrid;
    private TextView mEmptyEpisodeLabel;
    private ProgressBar mSpinner;
    private EpisodeAdapter mEpisodeAdapter;

    public VodDetailDialog(Context context, VodItem vodItem, Site site, OnPlayEpisodeListener playListener) {
        super(context, android.R.style.Theme_Translucent_NoTitleBar_Fullscreen);
        mVodItem = vodItem;
        mSite = site;
        mPlayListener = playListener;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        requestWindowFeature(Window.FEATURE_NO_TITLE);

        Context ctx = getContext();
        FrameLayout overlay = new FrameLayout(ctx);
        overlay.setBackgroundColor(Color.parseColor("#BF07090D"));
        int padH = TvUiKit.dp(ctx, 72);
        int padV = TvUiKit.dp(ctx, 28);
        overlay.setPadding(padH, padV, padH, padV);

        LinearLayout card = new LinearLayout(ctx);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(TvUiKit.roundedRect(
                Color.parseColor("#161922"),
                TvUiKit.dp(ctx, 14),
                Color.parseColor("#2E374A"),
                TvUiKit.dp(ctx, 1.5f)
        ));
        int innerPad = TvUiKit.dp(ctx, 22);
        card.setPadding(innerPad, TvUiKit.dp(ctx, 18), innerPad, TvUiKit.dp(ctx, 18));

        // 1. Top Info Area: Poster on Left + Meta & Play button on Right
        LinearLayout topSection = new LinearLayout(ctx);
        topSection.setOrientation(LinearLayout.HORIZONTAL);

        FrameLayout posterWrap = new FrameLayout(ctx);
        posterWrap.setBackground(TvUiKit.roundedRect(
                Color.parseColor("#232836"),
                TvUiKit.dp(ctx, 10),
                Color.parseColor("#353E54"),
                TvUiKit.dp(ctx, 1)
        ));
        mPosterView = new ImageView(ctx);
        mPosterView.setScaleType(ImageView.ScaleType.CENTER_CROP);
        posterWrap.addView(mPosterView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        topSection.addView(posterWrap, new LinearLayout.LayoutParams(
                TvUiKit.dp(ctx, 145), TvUiKit.dp(ctx, 205)));

        // Right metadata column
        LinearLayout infoCol = new LinearLayout(ctx);
        infoCol.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams infoColLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        infoColLp.leftMargin = TvUiKit.dp(ctx, 20);

        LinearLayout titleBar = new LinearLayout(ctx);
        titleBar.setOrientation(LinearLayout.HORIZONTAL);
        titleBar.setGravity(Gravity.CENTER_VERTICAL);

        mTitleLabel = new TextView(ctx);
        mTitleLabel.setTextColor(TvUiKit.COLOR_TEXT_PRIMARY);
        mTitleLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 21);
        mTitleLabel.setTypeface(Typeface.DEFAULT_BOLD);
        mTitleLabel.setSingleLine(true);
        mTitleLabel.setEllipsize(TextUtils.TruncateAt.END);
        titleBar.addView(mTitleLabel, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView closeBtn = TvUiKit.makeActionButton(ctx, "返回", false);
        closeBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                dismiss();
            }
        });
        titleBar.addView(closeBtn);
        infoCol.addView(titleBar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        mMetaLabel = new TextView(ctx);
        mMetaLabel.setTextColor(TvUiKit.COLOR_ACCENT_BRIGHT);
        mMetaLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        mMetaLabel.setTypeface(Typeface.DEFAULT_BOLD);
        LinearLayout.LayoutParams metaLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        metaLp.topMargin = TvUiKit.dp(ctx, 6);
        infoCol.addView(mMetaLabel, metaLp);

        mDirectorLabel = new TextView(ctx);
        mDirectorLabel.setTextColor(TvUiKit.COLOR_TEXT_SECONDARY);
        mDirectorLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        mDirectorLabel.setSingleLine(true);
        mDirectorLabel.setEllipsize(TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams dirLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dirLp.topMargin = TvUiKit.dp(ctx, 5);
        infoCol.addView(mDirectorLabel, dirLp);

        mCastLabel = new TextView(ctx);
        mCastLabel.setTextColor(TvUiKit.COLOR_TEXT_SECONDARY);
        mCastLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        mCastLabel.setMaxLines(2);
        mCastLabel.setEllipsize(TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams castLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        castLp.topMargin = TvUiKit.dp(ctx, 2);
        infoCol.addView(mCastLabel, castLp);

        mSynopsisLabel = new TextView(ctx);
        mSynopsisLabel.setTextColor(Color.parseColor("#C5CEE0"));
        mSynopsisLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        mSynopsisLabel.setMaxLines(3);
        mSynopsisLabel.setEllipsize(TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams synLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        synLp.topMargin = TvUiKit.dp(ctx, 6);
        infoCol.addView(mSynopsisLabel, synLp);

        mPlayFirstBtn = TvUiKit.makeActionButton(ctx, "▶  立即播放", true);
        mPlayFirstBtn.setPadding(TvUiKit.dp(ctx, 22), TvUiKit.dp(ctx, 9), TvUiKit.dp(ctx, 22), TvUiKit.dp(ctx, 9));
        mPlayFirstBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                triggerPlayEpisode(0);
            }
        });
        LinearLayout.LayoutParams playLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        playLp.topMargin = TvUiKit.dp(ctx, 12);
        infoCol.addView(mPlayFirstBtn, playLp);

        topSection.addView(infoCol, infoColLp);
        card.addView(topSection, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // 2. Divider
        View divider = new View(ctx);
        divider.setBackgroundColor(Color.parseColor("#242C3D"));
        LinearLayout.LayoutParams divLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, TvUiKit.dp(ctx, 1));
        divLp.topMargin = TvUiKit.dp(ctx, 14);
        divLp.bottomMargin = TvUiKit.dp(ctx, 10);
        card.addView(divider, divLp);

        // 3. Play Source Switcher Header
        LinearLayout sourceHeaderRow = new LinearLayout(ctx);
        sourceHeaderRow.setOrientation(LinearLayout.HORIZONTAL);
        sourceHeaderRow.setGravity(Gravity.CENTER_VERTICAL);

        TextView epHeader = new TextView(ctx);
        epHeader.setText("选集与线路");
        epHeader.setTextColor(TvUiKit.COLOR_TEXT_PRIMARY);
        epHeader.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        epHeader.setTypeface(Typeface.DEFAULT_BOLD);
        sourceHeaderRow.addView(epHeader);

        HorizontalScrollView sourceScroll = new HorizontalScrollView(ctx);
        sourceScroll.setHorizontalScrollBarEnabled(false);
        mSourceTabContainer = new LinearLayout(ctx);
        mSourceTabContainer.setOrientation(LinearLayout.HORIZONTAL);
        mSourceTabContainer.setGravity(Gravity.CENTER_VERTICAL);
        sourceScroll.addView(mSourceTabContainer);

        LinearLayout.LayoutParams srcScrollLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        srcScrollLp.leftMargin = TvUiKit.dp(ctx, 14);
        sourceHeaderRow.addView(sourceScroll, srcScrollLp);
        card.addView(sourceHeaderRow, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // 4. Episode Grid Container
        FrameLayout gridContainer = new FrameLayout(ctx);
        LinearLayout.LayoutParams gridLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        gridLp.topMargin = TvUiKit.dp(ctx, 10);

        mEpisodeGrid = new RecyclerView(ctx);
        mEpisodeGrid.setLayoutManager(new GridLayoutManager(ctx, 6));
        mEpisodeAdapter = new EpisodeAdapter();
        mEpisodeGrid.setAdapter(mEpisodeAdapter);
        gridContainer.addView(mEpisodeGrid, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        mEmptyEpisodeLabel = new TextView(ctx);
        mEmptyEpisodeLabel.setText("暂无可播放剧集");
        mEmptyEpisodeLabel.setTextColor(TvUiKit.COLOR_TEXT_MUTED);
        mEmptyEpisodeLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        mEmptyEpisodeLabel.setGravity(Gravity.CENTER);
        mEmptyEpisodeLabel.setVisibility(View.GONE);
        gridContainer.addView(mEmptyEpisodeLabel, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        mSpinner = new ProgressBar(ctx);
        FrameLayout.LayoutParams spinLp = new FrameLayout.LayoutParams(
                TvUiKit.dp(ctx, 36), TvUiKit.dp(ctx, 36), Gravity.CENTER);
        mSpinner.setVisibility(View.GONE);
        gridContainer.addView(mSpinner, spinLp);

        card.addView(gridContainer, gridLp);
        overlay.addView(card, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        setContentView(overlay);

        Window win = getWindow();
        if (win != null) {
            win.setLayout(WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT);
        }

        populateUI();
        mPlayFirstBtn.requestFocus();

        if ((mVodItem.playSources == null || mVodItem.playSources.isEmpty())
                && !TextUtils.isEmpty(mVodItem.vodId)) {
            loadFullDetail();
        }
    }

    private void loadFullDetail() {
        mSpinner.setVisibility(View.VISIBLE);
        mEmptyEpisodeLabel.setVisibility(View.GONE);
        TVBoxSourceManager.getInstance(getContext()).fetchDetailForVodId(
                mVodItem.vodId,
                mSite,
                new TVBoxSourceManager.VodDetailCallback() {
                    @Override
                    public void onResult(VodItem detail, Exception error) {
                        mSpinner.setVisibility(View.GONE);
                        if (detail != null) {
                            mVodItem = detail;
                            populateUI();
                        } else if (mVodItem.playSources == null || mVodItem.playSources.isEmpty()) {
                            mEmptyEpisodeLabel.setVisibility(View.VISIBLE);
                        }
                    }
                }
        );
    }

    private void populateUI() {
        Context ctx = getContext();
        mTitleLabel.setText(!TextUtils.isEmpty(mVodItem.vodName) ? mVodItem.vodName : "未知影片");

        List<String> metaParts = new ArrayList<>();
        if (!TextUtils.isEmpty(mVodItem.typeName)) metaParts.add(mVodItem.typeName);
        if (!TextUtils.isEmpty(mVodItem.vodRemarks)) metaParts.add(mVodItem.vodRemarks);
        if (!TextUtils.isEmpty(mVodItem.vodYear)) metaParts.add(mVodItem.vodYear);
        if (!TextUtils.isEmpty(mVodItem.vodArea)) metaParts.add(mVodItem.vodArea);
        mMetaLabel.setText(metaParts.isEmpty() ? "影视详情" : TextUtils.join("  ·  ", metaParts));

        mDirectorLabel.setText("导演：" + (!TextUtils.isEmpty(mVodItem.vodDirector) ? mVodItem.vodDirector : "未知"));
        mCastLabel.setText("主演：" + (!TextUtils.isEmpty(mVodItem.vodActor) ? mVodItem.vodActor : "未知"));
        mSynopsisLabel.setText(!TextUtils.isEmpty(mVodItem.vodContent) ? mVodItem.vodContent : "暂无剧情简介");

        TVBoxSourceManager.getInstance(ctx).loadImage(mVodItem.vodPic, mPosterView);

        rebuildSourceTabs();
        rebuildEpisodes();
    }

    private void rebuildSourceTabs() {
        Context ctx = getContext();
        mSourceTabContainer.removeAllViews();
        List<PlaySource> sources = mVodItem.playSources;
        if (sources == null || sources.isEmpty()) {
            return;
        }
        if (mSelectedSourceIndex < 0 || mSelectedSourceIndex >= sources.size()) {
            mSelectedSourceIndex = 0;
        }
        for (int i = 0; i < sources.size(); i++) {
            final int idx = i;
            PlaySource src = sources.get(i);
            boolean selected = (i == mSelectedSourceIndex);
            TextView tab = TvUiKit.makeActionButton(
                    ctx,
                    src.sourceName + " (" + src.episodes.size() + ")",
                    selected
            );
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (i > 0) {
                lp.leftMargin = TvUiKit.dp(ctx, 8);
            }
            tab.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    mSelectedSourceIndex = idx;
                    rebuildSourceTabs();
                    rebuildEpisodes();
                }
            });
            mSourceTabContainer.addView(tab, lp);
        }
    }

    private void rebuildEpisodes() {
        List<PlaySource> sources = mVodItem.playSources;
        boolean hasEpisodes = sources != null
                && mSelectedSourceIndex >= 0
                && mSelectedSourceIndex < sources.size()
                && !sources.get(mSelectedSourceIndex).episodes.isEmpty();

        mPlayFirstBtn.setEnabled(hasEpisodes);
        mPlayFirstBtn.setAlpha(hasEpisodes ? 1.0f : 0.45f);

        if (!hasEpisodes) {
            mEpisodeAdapter.setEpisodes(new ArrayList<PlayEpisode>());
            mEmptyEpisodeLabel.setVisibility(mSpinner.getVisibility() == View.VISIBLE ? View.GONE : View.VISIBLE);
            return;
        }

        mEmptyEpisodeLabel.setVisibility(View.GONE);
        mEpisodeAdapter.setEpisodes(sources.get(mSelectedSourceIndex).episodes);
    }

    private void triggerPlayEpisode(int episodeIndex) {
        List<PlaySource> sources = mVodItem.playSources;
        if (sources == null || mSelectedSourceIndex < 0 || mSelectedSourceIndex >= sources.size()) {
            return;
        }
        PlaySource src = sources.get(mSelectedSourceIndex);
        if (src.episodes.isEmpty()) {
            return;
        }
        int safeIdx = (episodeIndex >= 0 && episodeIndex < src.episodes.size()) ? episodeIndex : 0;
        dismiss();
        if (mPlayListener != null) {
            mPlayListener.onPlayEpisode(mVodItem, src, safeIdx);
        }
    }

    private class EpisodeAdapter extends RecyclerView.Adapter<EpisodeAdapter.VH> {
        private List<PlayEpisode> mEpisodes = new ArrayList<>();

        public void setEpisodes(List<PlayEpisode> episodes) {
            mEpisodes = episodes != null ? episodes : new ArrayList<PlayEpisode>();
            notifyDataSetChanged();
        }

        @NonNull
        @Override
        public VH onCreateViewHolder(@NonNull ViewGroup parent, int viewType) {
            Context ctx = parent.getContext();
            TextView btn = new TextView(ctx);
            btn.setTextColor(TvUiKit.COLOR_TEXT_PRIMARY);
            btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            btn.setGravity(Gravity.CENTER);
            btn.setSingleLine(true);
            btn.setEllipsize(TextUtils.TruncateAt.MIDDLE);
            int padH = TvUiKit.dp(ctx, 10);
            int padV = TvUiKit.dp(ctx, 9);
            btn.setPadding(padH, padV, padH, padV);

            RecyclerView.LayoutParams lp = new RecyclerView.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            int m = TvUiKit.dp(ctx, 4);
            lp.setMargins(m, m, m, m);
            btn.setLayoutParams(lp);

            TvUiKit.bindTvFocusStyle(
                    btn,
                    Color.parseColor("#222736"),
                    TvUiKit.COLOR_ACCENT,
                    Color.parseColor("#323B4E"),
                    Color.WHITE,
                    7f,
                    1.05f
            );
            return new VH(btn);
        }

        @Override
        public void onBindViewHolder(@NonNull VH holder, int position) {
            final int pos = position;
            PlayEpisode ep = mEpisodes.get(position);
            holder.button.setText(ep.title);
            holder.button.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    triggerPlayEpisode(pos);
                }
            });
        }

        @Override
        public int getItemCount() {
            return mEpisodes.size();
        }

        class VH extends RecyclerView.ViewHolder {
            final TextView button;

            VH(TextView itemView) {
                super(itemView);
                button = itemView;
            }
        }
    }
}
